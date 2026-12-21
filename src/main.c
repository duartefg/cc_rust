#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include "arena.h"
#include "lexer.h"
#include "pp.h"
#include "diag.h"
#include "ast.h"
#include "hir.h"
#include "mir.h"
#include "codegen.h"

typedef struct {
    const char *input_file;
    const char *output_file;
    bool preprocess_only; // -E
    bool emit_ast;
    bool emit_hir;
    bool emit_mir;
    bool emit_asm_only; // -S
    bool no_safety;     // --no-safety (bypass MIR borrow/safety errors)
    bool no_color;      // --no-color
    // Preprocessor options in command-line order: "-I", "-D" or "-U", then the argument
    const char *pp_flags[256][2];
    int pp_flag_count;
} CompilerOptions;

static void print_usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s <input.c> [options]\n\n"
        "Options:\n"
        "  -o <file>      Write output binary (or assembly with -S) to <file> (default: a.out)\n"
        "  -E             Preprocess only; write the expanded tokens to stdout\n"
        "  -S             Compile only; emit x86_64 assembly (.s) and do not assemble/link\n"
        "  -I <dir>       Search <dir> for #include files, before the system directories\n"
        "  -D <name>[=v]  Define macro <name> as v (default 1)\n"
        "  -U <name>      Undefine macro <name>\n"
        "  --emit-ast     Print parsed Abstract Syntax Tree and exit\n"
        "  --emit-hir     Print type-checked High-Level IR and exit\n"
        "  --emit-mir     Print Mid-Level IR Control Flow Graph and exit\n"
        "  --no-safety    Compile as plain C: no borrow & memory safety checks, no inserted free()\n"
        "  --no-color     Disable ANSI terminal colors in diagnostics\n"
        "  -h, --help     Show this help message\n",
        prog);
}

static bool parse_args(int argc, char **argv, CompilerOptions *opts) {
    memset(opts, 0, sizeof(CompilerOptions));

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
        } else if (argv[i][0] == '-' && (argv[i][1] == 'I' || argv[i][1] == 'D' || argv[i][1] == 'U')) {
            const char *flag = argv[i][1] == 'I' ? "-I" : argv[i][1] == 'D' ? "-D" : "-U";
            const char *value = argv[i] + 2;
            if (*value == '\0') {
                if (i + 1 >= argc) {
                    fprintf(stderr, "error: missing argument after `%s`\n", flag);
                    return false;
                }
                value = argv[++i];
            }
            if (opts->pp_flag_count == (int)(sizeof(opts->pp_flags) / sizeof(opts->pp_flags[0]))) {
                fprintf(stderr, "error: too many -I, -D and -U options\n");
                return false;
            }
            opts->pp_flags[opts->pp_flag_count][0] = flag;
            opts->pp_flags[opts->pp_flag_count][1] = value;
            opts->pp_flag_count++;
        } else if (strcmp(argv[i], "-E") == 0) {
            opts->preprocess_only = true;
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
    lexer_join_lines(buf);
    fclose(f);
    return buf;
}

// -E: the tokens the parser would see. A token that starts a source line starts an
// output line; a macro's expansion stays on the line of its call.
static void print_preprocessed(Preprocessor *pp) {
    bool line_empty = true;
    for (;;) {
        Token t = pp_next_token(pp);
        if (t.type == TOKEN_EOF) break;
        if (!line_empty && t.at_bol) {
            putchar('\n');
            line_empty = true;
        }
        if (!line_empty && t.has_space) putchar(' ');
        printf("%.*s", t.length, t.start);
        line_empty = false;
    }
    if (!line_empty) putchar('\n');
}

static int compile(int argc, char **argv) {
    CompilerOptions opts;
    if (!parse_args(argc, argv, &opts)) {
        return 1;
    }

    Arena ast_arena, hir_arena, mir_arena;
    arena_init(&ast_arena, ARENA_DEFAULT_BLOCK_SIZE);
    arena_init(&hir_arena, ARENA_DEFAULT_BLOCK_SIZE);
    arena_init(&mir_arena, ARENA_DEFAULT_BLOCK_SIZE);

    StringInterner interner;
    interner_init(&interner, 256);

    DiagEngine diag;
    bool use_color = !opts.no_color && isatty(STDERR_FILENO);
    diag_init(&diag, use_color);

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
    for (int i = 0; i < opts.pp_flag_count; i++) {
        const char *flag = opts.pp_flags[i][0], *value = opts.pp_flags[i][1];
        if (strcmp(flag, "-I") == 0) {
            pp_add_include_dir(&pp, value);
        } else if (strcmp(flag, "-D") == 0) {
            pp_define(&pp, value);
        } else {
            pp_undef(&pp, value);
        }
    }

    if (opts.preprocess_only) {
        print_preprocessed(&pp);
        goto finish;
    }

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

    // 3. Control Flow Lowering, Borrow/Safety Check & Drop Elaboration -> MIR
    MirModule *mir = mir_lower_hir(hir, &mir_arena, &interner, &diag);

    if (!opts.no_safety) {
        mir_check_safety(mir, &diag);
        mir_check_freed_members(mir, &diag);
        if (diag.error_count > 0) goto finish;

        // Synthesize Rust-style `free()` calls and drop flags. They are only right in a
        // program that passed the checks: another may still use what they free.
        mir_elaborate_drops(mir, &mir_arena, &interner);
    }

    if (opts.emit_mir) {
        mir_print(mir);
        goto finish;
    }

    mir_optimize(mir);

    // 4. Backend: x86_64 Assembly Emission & Native Linking
    if (opts.emit_asm_only) {
        if (!codegen_emit_x86_64(mir, opts.output_file)) {
            diag.error_count++;
        }
    } else {
        char tmp_asm[256];
        snprintf(tmp_asm, sizeof(tmp_asm), "/tmp/cc_rust_%d.s", getpid());

        if (!codegen_emit_x86_64(mir, tmp_asm)) {
            diag.error_count++;
            goto finish;
        }

        char cmd[1024];
        // libm is separate from libc; `--as-needed` leaves it out when nothing uses it
        snprintf(cmd, sizeof(cmd), "gcc %s -o %s -Wl,--as-needed -lm", tmp_asm, opts.output_file);
        int rc = system(cmd);
        remove(tmp_asm);

        if (rc != 0) {
            fprintf(stderr, "error: linker failed with exit code %d\n", rc);
            diag.error_count++;
        }
    }

finish:
    if (diag.error_count > 0) {
        fprintf(stderr, "error: aborting due to %d previous error(s)\n", diag.error_count);
    }

    int status = diag.error_count > 0 ? 1 : 0;
    diag_free(&diag);
    arena_free(&ast_arena);
    arena_free(&hir_arena);
    arena_free(&mir_arena);
    interner_free(&interner);
    return status;
}

// Every pass recurses once per level of nesting, up to PARSER_MAX_NESTING levels (an
// expression and the statements around it), and the sanitizer build uses several KB of
// stack per level. The compiler runs on a thread with a stack sized for that; the pages
// are reserved, not used, so ordinary programs do not pay for it.
#define COMPILER_STACK_SIZE ((size_t)512 * 1024 * 1024)

typedef struct {
    int argc;
    char **argv;
    int status;
} CompileJob;

static void *compile_thread(void *arg) {
    CompileJob *job = arg;
    job->status = compile(job->argc, job->argv);
    return NULL;
}

int main(int argc, char **argv) {
    CompileJob job = { argc, argv, 1 };
    pthread_attr_t attr;
    pthread_t thread;
    bool started = pthread_attr_init(&attr) == 0 &&
                   pthread_attr_setstacksize(&attr, COMPILER_STACK_SIZE) == 0 &&
                   pthread_create(&thread, &attr, compile_thread, &job) == 0;
    if (!started) {
        // No large stack available: compile on the main stack, as deep as it allows
        return compile(argc, argv);
    }
    pthread_join(thread, NULL);
    pthread_attr_destroy(&attr);
    return job.status;
}
