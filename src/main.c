#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include "arena.h"
#include "lexer.h"
#include "pp.h"
#include "diag.h"
#include "ast.h"
#include "hir.h"
#include "mir.h"
#include "codegen.h"
#include "lint.h"

typedef struct {
    const char *input_file;
    const char *output_file;
    bool emit_ast;
    bool emit_hir;
    bool emit_mir;
    bool emit_asm_only; // -S
    bool no_safety;     // --no-safety (bypass MIR borrow/safety errors)
    bool no_color;      // --no-color
    bool overflow_checks; // -C overflow-checks=on|off (default on, like a rustc debug build)
    const char *explain_code; // --explain EXXXX

    // Lint level flags in command-line order (`-A x -W x -D x`)
    struct { const char *name; LintLevel level; } lint_flags[64];
    int lint_flag_count;
} CompilerOptions;

static void print_usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s <input.c> [options]\n\n"
        "Options:\n"
        "  -o <file>      Write output binary (or assembly with -S) to <file> (default: a.out)\n"
        "  -S             Compile only; emit x86_64 assembly (.s) and do not assemble/link\n"
        "  --emit-ast     Print parsed Abstract Syntax Tree and exit\n"
        "  --emit-hir     Print type-checked High-Level IR and exit\n"
        "  --emit-mir     Print Mid-Level IR Control Flow Graph and exit\n"
        "  --no-safety    Disable compile-time Rust-style borrow & memory safety checks\n"
        "  --no-color     Disable ANSI terminal colors in diagnostics\n"
        "  -A <lint>      Allow a lint (e.g. `-A unused-variables`)\n"
        "  -W <lint>      Warn on a lint\n"
        "  -D <lint>      Deny a lint; `-D warnings` turns every warning into an error\n"
        "  -C overflow-checks=<on|off>\n"
        "                 Panic at runtime on integer overflow (default: on)\n"
        "  --explain <code>\n"
        "                 Explain an error code such as E0382\n"
        "\nLints: unused_variables, unused_assignments, unreachable_code, dead_code (warn);\n"
        "       overflowing_literals, arithmetic_overflow, unconditional_panic (deny)\n"
        "  -h, --help     Show this help message\n",
        prog);
}

static bool parse_args(int argc, char **argv, CompilerOptions *opts) {
    memset(opts, 0, sizeof(CompilerOptions));
    opts->overflow_checks = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            exit(0);
        } else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "error: missing filename after `-o`\n");
                return false;
            }
            opts->output_file = argv[++i];
        } else if (strcmp(argv[i], "-S") == 0) {
            opts->emit_asm_only = true;
        } else if (strcmp(argv[i], "--emit-ast") == 0) {
            opts->emit_ast = true;
        } else if (strcmp(argv[i], "--emit-hir") == 0) {
            opts->emit_hir = true;
        } else if (strcmp(argv[i], "--emit-mir") == 0) {
            opts->emit_mir = true;
        } else if (strcmp(argv[i], "--no-safety") == 0) {
            opts->no_safety = true;
        } else if (strcmp(argv[i], "--no-color") == 0) {
            opts->no_color = true;
        } else if (strcmp(argv[i], "--explain") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "error: missing error code after `--explain`\n");
                return false;
            }
            opts->explain_code = argv[++i];
            return true;
        } else if ((argv[i][0] == '-' && (argv[i][1] == 'A' || argv[i][1] == 'W' || argv[i][1] == 'D'))) {
            // Accept both `-A lint` and `-Alint`
            char flag = argv[i][1];
            const char *name = argv[i][2] ? argv[i] + 2 : (i + 1 < argc ? argv[++i] : NULL);
            if (!name) {
                fprintf(stderr, "error: missing lint name after `-%c`\n", flag);
                return false;
            }
            if (opts->lint_flag_count < 64) {
                opts->lint_flags[opts->lint_flag_count].name = name;
                opts->lint_flags[opts->lint_flag_count].level =
                    flag == 'A' ? LINT_LEVEL_ALLOW : flag == 'W' ? LINT_LEVEL_WARN : LINT_LEVEL_DENY;
                opts->lint_flag_count++;
            }
        } else if (strcmp(argv[i], "-C") == 0 || strncmp(argv[i], "-C", 2) == 0) {
            const char *val = argv[i][2] ? argv[i] + 2 : (i + 1 < argc ? argv[++i] : "");
            if (strcmp(val, "overflow-checks=on") == 0 || strcmp(val, "overflow-checks=yes") == 0 ||
                strcmp(val, "overflow-checks") == 0) {
                opts->overflow_checks = true;
            } else if (strcmp(val, "overflow-checks=off") == 0 || strcmp(val, "overflow-checks=no") == 0) {
                opts->overflow_checks = false;
            } else {
                fprintf(stderr, "error: unknown codegen option `%s`\n", val);
                return false;
            }
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "error: unrecognized command-line option `%s`\n", argv[i]);
            return false;
        } else {
            if (opts->input_file) {
                fprintf(stderr, "error: multiple input files are not yet supported (`%s`)\n", argv[i]);
                return false;
            }
            opts->input_file = argv[i];
        }
    }

    if (!opts->input_file) {
        fprintf(stderr, "error: no input file specified\n\n");
        print_usage(argv[0]);
        return false;
    }

    if (!opts->output_file) {
        opts->output_file = opts->emit_asm_only ? "out.s" : "a.out";
    }

    return true;
}

static char *read_source_file(Arena *arena, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);

    char *buf = arena_alloc_aligned(arena, (size_t)size + 1, 1);
    size_t read_bytes = fread(buf, 1, (size_t)size, f);
    buf[read_bytes] = '\0';
    fclose(f);
    return buf;
}

int main(int argc, char **argv) {
    CompilerOptions opts;
    if (!parse_args(argc, argv, &opts)) {
        return 1;
    }

    if (opts.explain_code) {
        if (!diag_explain(opts.explain_code)) {
            fprintf(stderr, "error: `%s` is not a valid error code known to cc_rust\n", opts.explain_code);
            return 1;
        }
        return 0;
    }

    DiagEngine diag;
    bool use_color = !opts.no_color && isatty(STDERR_FILENO);
    diag_init(&diag, use_color);
    for (int i = 0; i < opts.lint_flag_count; i++) {
        if (!diag_set_lint_level(&diag, opts.lint_flags[i].name, opts.lint_flags[i].level)) {
            fprintf(stderr, "error: unknown lint: `%s`\n", opts.lint_flags[i].name);
            return 1;
        }
    }

    Arena ast_arena, hir_arena, mir_arena;
    arena_init(&ast_arena, ARENA_DEFAULT_BLOCK_SIZE);
    arena_init(&hir_arena, ARENA_DEFAULT_BLOCK_SIZE);
    arena_init(&mir_arena, ARENA_DEFAULT_BLOCK_SIZE);

    StringInterner interner;
    interner_init(&interner, 256);

    char *source = read_source_file(&ast_arena, opts.input_file);
    if (!source) {
        arena_free(&ast_arena);
        arena_free(&hir_arena);
        arena_free(&mir_arena);
        interner_free(&interner);
        return 1;
    }

    // 1. Frontend: Lexing, Preprocessing & Parsing -> AST
    Preprocessor pp;
    pp_init(&pp, &ast_arena, &interner, &diag, opts.input_file, source);

    Parser parser;
    parser_init(&parser, &pp, &ast_arena, &interner, &diag);
    AstTranslationUnit *tu = parse_translation_unit(&parser);

    if (diag.error_count > 0) goto finish;

    if (opts.emit_ast) {
        ast_print(tu);
        goto finish;
    }

    // 2. Semantic Analysis & Type Checking -> HIR
    HirModule *hir = typeck_lower_ast(tu, &hir_arena, &interner, &diag);
    // Keep ast_arena alive because DiagEngine reads source buffers from it during MIR checks!

    if (diag.error_count > 0) goto finish;

    if (opts.emit_hir) {
        hir_print(hir);
        goto finish;
    }

    // 2b. rustc-style lints: reachability, missing returns, unused items, constant panics
    // HIR is well-typed here, so lowering still runs on lint errors and every
    // lint (including MIR `unused_assignments`) is reported in one go
    lint_check_module(hir, &diag);

    // 3. Control Flow Lowering, Borrow/Safety Check & Drop Elaboration -> MIR
    MirModule *mir = mir_lower_hir(hir, &mir_arena, &interner, &diag);
    mir_check_liveness(mir, &diag);

    if (!opts.no_safety) {
        mir_check_safety(mir, &diag);
    }
    if (diag.error_count > 0) goto finish;

    // Step 3b: Synthesize Rust-style `free()` calls and drop flags AFTER safety passes
    mir_elaborate_drops(mir, &mir_arena, &interner);

    if (opts.emit_mir) {
        mir_print(mir);
        goto finish;
    }

    // 4. Backend: x86_64 Assembly Emission & Native Linking
    CodegenOptions cg_opts = { .overflow_checks = opts.overflow_checks, .diag = &diag };
    if (opts.emit_asm_only) {
        if (!codegen_emit_x86_64(mir, opts.output_file, &cg_opts)) {
            diag.error_count++;
        }
    } else {
        char tmp_asm[256];
        snprintf(tmp_asm, sizeof(tmp_asm), "/tmp/cc_rust_%d.s", getpid());

        if (!codegen_emit_x86_64(mir, tmp_asm, &cg_opts)) {
            diag.error_count++;
            goto finish;
        }

        char cmd[1024];
        snprintf(cmd, sizeof(cmd), "gcc %s -o %s", tmp_asm, opts.output_file);
        int rc = system(cmd);
        remove(tmp_asm);

        if (rc != 0) {
            fprintf(stderr, "error: linker failed with exit code %d\n", rc);
            diag.error_count++;
        }
    }

finish:
    diag_print_summary(&diag);

    arena_free(&ast_arena);
    arena_free(&hir_arena);
    arena_free(&mir_arena);
    interner_free(&interner);
    return diag.error_count > 0 ? 1 : 0;
}
