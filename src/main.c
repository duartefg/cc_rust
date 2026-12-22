#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include "arena.h"
#include "lexer.h"
#include "pp.h"
#include "diag.h"
#include "ast.h"
#include "hir.h"
#include "mir.h"
#include "codegen.h"
#include "platform.h"

typedef struct {
    const char **input_files;   // In command-line order
    int input_count;
    const char *output_file;
    bool output_given;   // -o
    bool preprocess_only; // -E
    bool emit_ast;
    bool emit_hir;
    bool emit_mir;
    bool emit_asm_only; // -S
    bool no_safety;     // --no-safety (bypass MIR borrow/safety errors)
    bool no_color;      // --no-color
    bool check_only;    // --check
    // Preprocessor options in command-line order: "-I", "-D" or "-U", then the argument
    const char *pp_flags[256][2];
    int pp_flag_count;
} CompilerOptions;

static void print_usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s <input.c>... [options]\n\n"
        "Several files are checked together, so that a call to a function of another of them\n"
        "uses what that function does, and linked into one program.\n\n"
        "Options:\n"
        "  -o <file>      Write output binary (or assembly with -S) to <file> (default: a.out)\n"
        "  -E             Preprocess only; write the expanded tokens to stdout\n"
        "  -S             Compile only; emit x86_64 assembly (.s) and do not assemble/link. With\n"
        "                 several files, each goes to its name with `.s` for `.c`, here\n"
        "  --check        Run the checks only; write nothing\n"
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
    opts->input_files = xmalloc(((size_t)argc + 1) * sizeof(const char *));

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
            opts->output_given = true;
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
        } else if (strcmp(argv[i], "--check") == 0) {
            opts->check_only = true;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "error: unrecognized command-line option `%s`\n", argv[i]);
            return false;
        } else {
            opts->input_files[opts->input_count++] = argv[i];
        }
    }

    if (opts->input_count == 0) {
        fprintf(stderr, "error: no input file specified\n\n");
        print_usage(argv[0]);
        return false;
    }

    if (opts->input_count > 1 && opts->emit_asm_only && opts->output_given && !opts->check_only) {
        fprintf(stderr, "error: `-o` cannot name the output of `-S` with several input files\n");
        return false;
    }

    if (!opts->output_file) {
        opts->output_file = opts->emit_asm_only ? "out.s" : "a.out";
    }

    return true;
}

// The text of the file at `path`, which the caller frees, or NULL
static char *read_source_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);

    char *buf = xmalloc((size_t)(size > 0 ? size : 0) + 1);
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

// The assembly file for `input` when several are compiled with -S: its name, in the current
// directory, with `.s` in place of `.c`
static void asm_name(const char *input, char *out, size_t cap) {
    const char *base = strrchr(input, '/');
    base = base ? base + 1 : input;
    size_t len = strlen(base);
    if (len > 2 && strcmp(base + len - 2, ".c") == 0) len -= 2;
    snprintf(out, cap, "%.*s.s", (int)len, base);
}

// Links the assembly of `count` files into `output` with gcc. False if that fails.
static bool link_program(MirModule *const *mods, int count, const char *output) {
    char (*tmp)[64] = xmalloc(((size_t)count + 1) * sizeof(*tmp));
    size_t cmd_len = strlen(output) + 64;
    bool ok = true;
    int written = 0;
    for (int m = 0; m < count && ok; m++) {
        snprintf(tmp[m], sizeof(tmp[m]), "/tmp/cc_rust_%lu_%d.s", platform_process_id(), m);
        ok = codegen_emit_x86_64(mods[m], tmp[m]);
        if (ok) written++;
        cmd_len += strlen(tmp[m]) + 1;
    }
    if (ok) {
        // libm is separate from libc; `--as-needed` leaves it out when nothing uses it
        char *cmd = xmalloc(cmd_len);
        size_t at = (size_t)snprintf(cmd, cmd_len, "gcc");
        for (int m = 0; m < count; m++) at += (size_t)snprintf(cmd + at, cmd_len - at, " %s", tmp[m]);
        snprintf(cmd + at, cmd_len - at, " -o %s -Wl,--as-needed -lm", output);
        int rc = system(cmd);
        free(cmd);
        if (rc != 0) {
            fprintf(stderr, "error: linker failed with exit code %d\n", rc);
            ok = false;
        }
    }
    for (int m = 0; m < written; m++) remove(tmp[m]);
    free(tmp);
    return ok;
}

static int compile(int argc, char **argv) {
    CompilerOptions opts;
    if (!parse_args(argc, argv, &opts)) {
        free(opts.input_files);
        return 1;
    }

    Arena ast_arena, hir_arena, mir_arena;
    arena_init(&ast_arena, ARENA_DEFAULT_BLOCK_SIZE);
    arena_init(&hir_arena, ARENA_DEFAULT_BLOCK_SIZE);
    arena_init(&mir_arena, ARENA_DEFAULT_BLOCK_SIZE);

    StringInterner interner;
    interner_init(&interner, 256);

    DiagEngine diag;
    bool use_color = !opts.no_color && platform_stderr_is_terminal();
    diag_init(&diag, use_color);

    // Each file has its own preprocessor and parser; the arenas, names and messages are shared.
    // The sources stay to the end: messages quote them.
    int n_files = opts.input_count;
    char **sources = xcalloc((size_t)n_files + 1, sizeof(char *));
    MirModule **mods = xcalloc((size_t)n_files + 1, sizeof(MirModule *));
    int n_mods = 0;
    bool failed = false;

    for (int f = 0; f < n_files; f++) {
        const char *path = opts.input_files[f];
        sources[f] = read_source_file(path);
        if (!sources[f]) {
            failed = true;
            continue;
        }

        // 1. Frontend: Lexing, Preprocessing & Parsing -> AST
        Preprocessor pp_state;
        Preprocessor *pp = &pp_state;
        pp_init(pp, &ast_arena, &interner, &diag, path, sources[f]);
        for (int i = 0; i < opts.pp_flag_count; i++) {
            const char *flag = opts.pp_flags[i][0], *value = opts.pp_flags[i][1];
            if (strcmp(flag, "-I") == 0) {
                pp_add_include_dir(pp, value);
            } else if (strcmp(flag, "-D") == 0) {
                pp_define(pp, value);
            } else {
                pp_undef(pp, value);
            }
        }
        if (opts.preprocess_only) {
            print_preprocessed(pp);
            continue;
        }

        Parser parser;
        parser_init(&parser, pp, &ast_arena, &interner, &diag);
        AstTranslationUnit *tu = parse_translation_unit(&parser);
        if (diag.error_count > 0) continue;   // Go on, to report the other files' errors too
        if (opts.emit_ast) {
            ast_print(tu);
            continue;
        }

        // 2. Semantic Analysis & Type Checking -> HIR
        HirModule *hir = typeck_lower_ast(tu, &hir_arena, &interner, &diag);
        if (diag.error_count > 0) continue;
        if (opts.emit_hir) {
            hir_print(hir);
            continue;
        }

        // 3. Control Flow Lowering -> MIR
        mods[n_mods++] = mir_lower_hir(hir, &mir_arena, &interner, &diag);
    }
    if (failed || diag.error_count > 0 || opts.preprocess_only || opts.emit_ast || opts.emit_hir) goto finish;

    // Borrow/Safety Check & Drop Elaboration, of all the files together: a call to a function
    // of another of them uses what that function does
    mir_infer_flows(mods, n_mods, &mir_arena);
    if (!opts.no_safety) {
        mir_check_safety(mods, n_mods, &diag);
        for (int m = 0; m < n_mods; m++) mir_check_freed_members(mods[m], &diag);
        if (diag.error_count > 0) goto finish;

        // Synthesize Rust-style `free()` calls and drop flags. They are only right in a
        // program that passed the checks: another may still use what they free.
        for (int m = 0; m < n_mods; m++) mir_elaborate_drops(mods[m], &mir_arena, &interner);
    }

    if (opts.emit_mir) {
        for (int m = 0; m < n_mods; m++) mir_print(mods[m]);
        goto finish;
    }
    if (opts.check_only) goto finish;

    for (int m = 0; m < n_mods; m++) mir_optimize(mods[m]);

    // 4. Backend: x86_64 Assembly Emission & Native Linking
    if (opts.emit_asm_only) {
        for (int m = 0; m < n_mods; m++) {
            char name[4096];
            if (n_mods == 1) snprintf(name, sizeof(name), "%s", opts.output_file);
            else asm_name(opts.input_files[m], name, sizeof(name));
            if (!codegen_emit_x86_64(mods[m], name)) diag.error_count++;
        }
    } else if (!link_program(mods, n_mods, opts.output_file)) {
        diag.error_count++;
    }

finish:
    if (diag.error_count > 0) {
        fprintf(stderr, "error: aborting due to %d previous error(s)\n", diag.error_count);
    }

    int status = failed || diag.error_count > 0 ? 1 : 0;
    free(mods);
    for (int f = 0; f < n_files; f++) free(sources[f]);
    free(sources);
    free(opts.input_files);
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

static void compile_job(void *arg) {
    CompileJob *job = arg;
    job->status = compile(job->argc, job->argv);
}

int main(int argc, char **argv) {
    CompileJob job = { argc, argv, 1 };
    if (!platform_run_with_stack(compile_job, &job, COMPILER_STACK_SIZE)) {
        // No large stack available: compile on the main stack, as deep as it allows
        compile_job(&job);
    }
    return job.status;
}
