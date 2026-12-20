#include "diag.h"
#include <stdio.h>
#include <string.h>

#define ANSI_RESET   "\033[0m"
#define ANSI_BOLD    "\033[1m"
#define ANSI_RED     "\033[1;31m"
#define ANSI_YELLOW  "\033[1;33m"
#define ANSI_BLUE    "\033[1;34m"
#define ANSI_CYAN    "\033[1;36m"

void diag_register_source(DiagEngine *diag, InternedStr filename, const char *source) {
    if (!filename || !source) return;
    for (int i = 0; i < diag->file_count; i++) {
        if (diag->files[i].filename == filename) {
            diag->files[i].source = source;
            return;
        }
    }
    if (diag->file_count < DIAG_MAX_SOURCES) {
        diag->files[diag->file_count].filename = filename;
        diag->files[diag->file_count].source = source;
        diag->file_count++;
    }
}

static const char *diag_find_source(const DiagEngine *diag, const char *filename) {
    if (!filename) return NULL;
    for (int i = 0; i < diag->file_count; i++) {
        // Check pointer equality first (fast path), fall back to strcmp
        if (diag->files[i].filename == filename ||
            strcmp(diag->files[i].filename, filename) == 0) {
            return diag->files[i].source;
        }
    }
    return NULL;
}

// Finds the start and end pointers of a 1-based line number in `source`
static bool find_line_bounds(const char *source, int target_line,
                             const char **out_start, int *out_len) {
    if (!source || target_line <= 0) return false;

    int current_line = 1;
    const char *p = source;

    while (*p != '\0' && current_line < target_line) {
        if (*p == '\n') current_line++;
        p++;
    }
    if (current_line != target_line) return false;

    const char *line_end = p;
    while (*line_end != '\0' && *line_end != '\n' && *line_end != '\r') {
        line_end++;
    }

    *out_start = p;
    *out_len = (int)(line_end - p);
    return true;
}

// Prints a `--> file:line:col` header plus the underlined source line.
// Returns the gutter width so footer lines (`= note:`) can align with it.
static int print_snippet(const DiagEngine *diag, const char *filename,
                         int line, const char *tok_start, int tok_len,
                         const char *caret_color, const char *label) {
    const char *c_blue  = diag->use_color ? ANSI_BLUE  : "";
    const char *c_reset = diag->use_color ? ANSI_RESET : "";
    const char *c_caret = diag->use_color ? caret_color : "";

    const char *source = diag_find_source(diag, filename);
    const char *line_start = NULL;
    int line_len = 0;

    if (!find_line_bounds(source, line, &line_start, &line_len)) {
        return 2;
    }

    // Compute 1-based column if tok_start lies inside this line
    int col = 1;
    if (tok_start && tok_start >= line_start && tok_start <= line_start + line_len) {
        col = (int)(tok_start - line_start) + 1;
    }

    // Calculate gutter width based on line number digits (minimum 2)
    int width = 2;
    for (int n = line; n >= 100; n /= 10) width++;

    // Location header:  --> file.c:line:col
    fprintf(stderr, "%*s%s-->%s %s:%d:%d\n",
            width, "", c_blue, c_reset, filename, line, col);

    // Empty gutter line
    fprintf(stderr, "%*s %s|%s\n", width, "", c_blue, c_reset);

    // Source code line:  5 |     return SQUARE(v + 1) + OFFSET;
    fprintf(stderr, "%s%*d |%s %.*s\n",
            c_blue, width, line, c_reset, line_len, line_start);

    // Underline gutter + carets:    |            ^^^^^^ label
    fprintf(stderr, "%*s %s|%s ", width, "", c_blue, c_reset);

    // Preserve tabs in leading indentation so carets align properly
    for (int i = 0; i < col - 1 && i < line_len; i++) {
        fputc(line_start[i] == '\t' ? '\t' : ' ', stderr);
    }

    int underline_len = tok_len > 0 ? tok_len : 1;
    if (col - 1 + underline_len > line_len && line_len > 0) {
        underline_len = line_len - (col - 1);
        if (underline_len <= 0) underline_len = 1;
    }

    fprintf(stderr, "%s", c_caret);
    for (int i = 0; i < underline_len; i++) {
        fputc('^', stderr);
    }
    if (label && label[0] != '\0') {
        fprintf(stderr, " %s", label);
    }
    fprintf(stderr, "%s\n", c_reset);
    return width;
}

int diag_column(const DiagEngine *diag, Span span) {
    const char *source = diag_find_source(diag, span.file);
    const char *line_start = NULL;
    int line_len = 0;
    if (!span.start || !find_line_bounds(source, span.line, &line_start, &line_len)) return 1;
    if (span.start < line_start || span.start > line_start + line_len) return 1;
    return (int)(span.start - line_start) + 1;
}

static void record_code(DiagEngine *diag, const char *code) {
    for (int i = 0; i < diag->code_count; i++) {
        if (strcmp(diag->codes[i], code) == 0) return;
    }
    if (diag->code_count < DIAG_MAX_CODES) diag->codes[diag->code_count++] = code;
}

void diag_emit_full(DiagEngine *diag, DiagLevel level, const char *code, Span span,
                    const char *message, const char *label,
                    const char *note, const char *help) {
    const char *level_str = "error";
    const char *level_color = ANSI_RED;

    if (level == DIAG_WARNING) {
        level_str = "warning";
        level_color = ANSI_YELLOW;
        diag->warning_count++;
    } else if (level == DIAG_NOTE) {
        level_str = "note";
        level_color = ANSI_CYAN;
    } else if (level == DIAG_HELP) {
        level_str = "help";
        level_color = ANSI_CYAN;
    } else {
        diag->error_count++;
    }

    const char *c_level = diag->use_color ? level_color : "";
    const char *c_bold  = diag->use_color ? ANSI_BOLD   : "";
    const char *c_blue  = diag->use_color ? ANSI_BLUE   : "";
    const char *c_reset = diag->use_color ? ANSI_RESET  : "";

    // Top-level header: error[E0382]: <message>
    if (code) {
        fprintf(stderr, "%s%s[%s]%s:%s %s%s\n",
                c_level, level_str, code, c_reset, c_bold, message, c_reset);
        if (level == DIAG_ERROR) record_code(diag, code);
    } else {
        fprintf(stderr, "%s%s%s:%s %s%s\n",
                c_level, level_str, c_reset, c_bold, message, c_reset);
    }

    // Primary span snippet
    int width = print_snippet(diag, span.file, span.line, span.start, span.length,
                              level_color, label);

    // If this token came from a #define macro or #include, emit a rustc-style expansion note
    if (span.expanded_from_file && span.expanded_from_line > 0) {
        const char *c_cyan = diag->use_color ? ANSI_CYAN : "";
        fprintf(stderr, "  %snote:%s in this expansion of macro or included header\n",
                c_cyan, c_reset);
        print_snippet(diag, span.expanded_from_file, span.expanded_from_line,
                      NULL, 0, ANSI_CYAN, "expanded from here");
    }

    // Footer lines:   = note: ...  /  = help: ...
    if (note || help) {
        fprintf(stderr, "%*s %s|%s\n", width, "", c_blue, c_reset);
    }
    if (note) {
        fprintf(stderr, "%*s %s=%s %snote%s: %s\n", width, "", c_blue, c_reset, c_bold, c_reset, note);
    }
    if (help) {
        fprintf(stderr, "%*s %s=%s %shelp%s: %s\n", width, "", c_blue, c_reset, c_bold, c_reset, help);
    }

    fprintf(stderr, "\n");
}

void diag_emit(DiagEngine *diag, DiagLevel level, Span span,
               const char *message, const char *label) {
    diag_emit_full(diag, level, NULL, span, message, label, NULL, NULL);
}

// ============================================================================
// LINTS (`-A` / `-W` / `-D`)
// ============================================================================

static const struct {
    const char *name;
    LintLevel default_level;
} LINT_TABLE[LINT_COUNT] = {
    [LINT_UNUSED_VARIABLES]     = { "unused_variables",     LINT_LEVEL_WARN },
    [LINT_UNUSED_ASSIGNMENTS]   = { "unused_assignments",   LINT_LEVEL_WARN },
    [LINT_UNREACHABLE_CODE]     = { "unreachable_code",     LINT_LEVEL_WARN },
    [LINT_DEAD_CODE]            = { "dead_code",            LINT_LEVEL_WARN },
    [LINT_OVERFLOWING_LITERALS] = { "overflowing_literals", LINT_LEVEL_DENY },
    [LINT_ARITHMETIC_OVERFLOW]  = { "arithmetic_overflow",  LINT_LEVEL_DENY },
    [LINT_UNCONDITIONAL_PANIC]  = { "unconditional_panic",  LINT_LEVEL_DENY },
};

const char *diag_lint_name(LintId lint) {
    return LINT_TABLE[lint].name;
}

void diag_init(DiagEngine *diag, bool use_color) {
    memset(diag, 0, sizeof(DiagEngine));
    diag->use_color = use_color;
    for (int i = 0; i < LINT_COUNT; i++) {
        diag->lint_levels[i] = LINT_TABLE[i].default_level;
    }
}

// Compares lint names treating `-` and `_` as equal (`unused-variables`)
static bool lint_name_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char ca = *a == '-' ? '_' : *a;
        char cb = *b == '-' ? '_' : *b;
        if (ca != cb) return false;
    }
    return *a == *b;
}

bool diag_set_lint_level(DiagEngine *diag, const char *name, LintLevel level) {
    if (strcmp(name, "warnings") == 0) {
        // `-D warnings` promotes every warning to an error; `-A warnings` silences them
        if (level == LINT_LEVEL_DENY) {
            diag->deny_warnings = true;
        } else {
            diag->deny_warnings = false;
            for (int i = 0; i < LINT_COUNT; i++) {
                if (diag->lint_levels[i] == LINT_LEVEL_WARN) {
                    diag->lint_levels[i] = level;
                    diag->lint_from_cli[i] = true;
                }
            }
        }
        return true;
    }
    for (int i = 0; i < LINT_COUNT; i++) {
        if (lint_name_eq(name, LINT_TABLE[i].name)) {
            diag->lint_levels[i] = level;
            diag->lint_from_cli[i] = true;
            return true;
        }
    }
    return false;
}

bool diag_lint(DiagEngine *diag, LintId lint, Span span, const char *message,
               const char *label, const char *help) {
    LintLevel lvl = diag->lint_levels[lint];
    if (lvl == LINT_LEVEL_ALLOW) return false;

    bool promoted = lvl == LINT_LEVEL_WARN && diag->deny_warnings;
    DiagLevel dl = (lvl == LINT_LEVEL_DENY || promoted) ? DIAG_ERROR : DIAG_WARNING;

    // rustc explains where a lint's level came from on its first occurrence
    char note[160];
    const char *note_ptr = NULL;
    if (!diag->lint_noted[lint]) {
        diag->lint_noted[lint] = true;
        char flag_name[64];
        snprintf(flag_name, sizeof(flag_name), "%s", LINT_TABLE[lint].name);
        for (char *c = flag_name; *c; c++) if (*c == '_') *c = '-';
        if (promoted) {
            snprintf(note, sizeof(note), "`-D %s` implied by `-D warnings`", flag_name);
        } else if (diag->lint_from_cli[lint]) {
            snprintf(note, sizeof(note), "requested on the command line with `%s %s`",
                     lvl == LINT_LEVEL_DENY ? "-D" : "-W", flag_name);
        } else {
            snprintf(note, sizeof(note), "`#[%s(%s)]` on by default",
                     lvl == LINT_LEVEL_DENY ? "deny" : "warn", LINT_TABLE[lint].name);
        }
        note_ptr = note;
    }

    diag_emit_full(diag, dl, NULL, span, message, label, note_ptr, help);
    return true;
}

void diag_print_summary(const DiagEngine *diag) {
    const char *c_red    = diag->use_color ? ANSI_RED    : "";
    const char *c_yellow = diag->use_color ? ANSI_YELLOW : "";
    const char *c_bold   = diag->use_color ? ANSI_BOLD   : "";
    const char *c_reset  = diag->use_color ? ANSI_RESET  : "";

    char warn_part[64] = "";
    if (diag->warning_count > 0) {
        snprintf(warn_part, sizeof(warn_part), "%d warning%s emitted",
                 diag->warning_count, diag->warning_count == 1 ? "" : "s");
    }

    if (diag->error_count == 0) {
        if (diag->warning_count > 0) {
            fprintf(stderr, "%swarning%s:%s %s%s\n\n", c_yellow, c_reset, c_bold, warn_part, c_reset);
        }
        return;
    }

    if (diag->error_count == 1) {
        fprintf(stderr, "%serror%s:%s aborting due to 1 previous error", c_red, c_reset, c_bold);
    } else {
        fprintf(stderr, "%serror%s:%s aborting due to %d previous errors",
                c_red, c_reset, c_bold, diag->error_count);
    }
    if (diag->warning_count > 0) fprintf(stderr, "; %s", warn_part);
    fprintf(stderr, "%s\n\n", c_reset);

    if (diag->code_count == 1) {
        fprintf(stderr, "%sFor more information about this error, try `cc_rust --explain %s`.%s\n",
                c_bold, diag->codes[0], c_reset);
    } else if (diag->code_count > 1) {
        fprintf(stderr, "%sSome errors have detailed explanations: ", c_bold);
        for (int i = 0; i < diag->code_count; i++) {
            fprintf(stderr, "%s%s", i ? ", " : "", diag->codes[i]);
        }
        fprintf(stderr, ".%s\n", c_reset);
        fprintf(stderr, "%sFor more information about an error, try `cc_rust --explain %s`.%s\n",
                c_bold, diag->codes[0], c_reset);
    }
}

// ============================================================================
// `--explain EXXXX`
// ============================================================================

static const struct {
    const char *code;
    const char *text;
} EXPLANATIONS[] = {
    { "E0061",
      "An invalid number of arguments was passed when calling a function.\n\n"
      "    int add(int a, int b);\n"
      "    add(1);          // error: expected 2 arguments, found 1\n" },
    { "E0070",
      "An assignment operator was used on a non-place expression.\n\n"
      "    1 = 3;           // error: a literal is not an lvalue\n" },
    { "E0268",
      "A loop keyword (`break` or `continue`) was used outside of a loop.\n\n"
      "    int f(void) { break; }   // error\n" },
    { "E0308",
      "Expected type did not match the received type.\n\n"
      "A common cause is a function with a non-`void` return type whose body can\n"
      "reach its closing brace without a `return` statement:\n\n"
      "    int sign(int x) {\n"
      "        if (x > 0) return 1;\n"
      "        if (x < 0) return -1;\n"
      "    }                // error: may reach end without returning `int`\n\n"
      "Add a `return` on every control-flow path.\n" },
    { "E0369",
      "A binary operation was attempted on a type which doesn't support it.\n\n"
      "    double d = 1.5;\n"
      "    int bits = d & 1;    // error: `&` needs integer operands\n" },
    { "E0069",
      "`return;` was used in a function with a non-`void` return type.\n\n"
      "    int f(void) { return; }   // error: must return an `int`\n" },
    { "E0072",
      "A struct contains itself by value, giving it infinite size.\n\n"
      "    struct List { int v; struct List next; };   // error\n\n"
      "Use a pointer instead: `struct List *next;`.\n" },
    { "E0277",
      "A value of the wrong kind was used where a specific capability is needed,\n"
      "for example indexing an array with a non-integer.\n\n"
      "    int a[3];\n"
      "    a[1.5] = 0;      // error: index must be an integer\n" },
    { "E0368",
      "A compound assignment operator was applied to unsupported types.\n\n"
      "    double d = 1.0;\n"
      "    d <<= 1;         // error: `<<=` needs integer operands\n" },
    { "E0594",
      "A `const`-qualified value was assigned to.\n\n"
      "    const int x = 3;\n"
      "    x = 5;           // error: cannot assign to `const` variable\n" },
    { "E0608",
      "An expression that is neither an array nor a pointer was indexed.\n\n"
      "    int x = 0;\n"
      "    x[0] = 1;        // error\n" },
    { "E0745",
      "The address of a temporary value was taken.\n\n"
      "    int *p = &(1 + 2);   // error: `1 + 2` has no storage\n" },
    { "E0381",
      "It is not allowed to use or capture an uninitialized variable.\n\n"
      "    int x;\n"
      "    int y = x + 1;   // error: `x` is used before being initialized\n\n"
      "Initialize the variable on every path before reading it.\n" },
    { "E0382",
      "A variable was used after its contents were moved elsewhere (or freed).\n\n"
      "    int *p = malloc(4);\n"
      "    int *q = p;      // ownership of the allocation moves to `q`\n"
      "    *p = 1;          // error: use of moved pointer `p`\n\n"
      "Use the new owner (`q`) instead, or don't transfer ownership.\n" },
    { "E0412",
      "A used type name is not in scope.\n\n"
      "    struct Foo *p;   // error if `struct Foo` was never declared\n" },
    { "E0425",
      "An unresolved name was used.\n\n"
      "    int y = undefined_var;   // error: not found in this scope\n" },
    { "E0428",
      "A type or function has been defined more than once.\n\n"
      "    int f(void) { return 0; }\n"
      "    int f(void) { return 1; }   // error: `f` defined twice\n" },
    { "E0515",
      "A pointer to a local variable was returned.\n\n"
      "    int *dangle(void) {\n"
      "        int x = 3;\n"
      "        return &x;   // error: `x` dies when the function returns\n"
      "    }\n\n"
      "Return the value itself, or allocate it with `malloc` and return ownership.\n" },
    { "E0597",
      "A borrowed value does not live long enough.\n\n"
      "    void store(int **out) {\n"
      "        int x = 3;\n"
      "        *out = &x;   // error: `out` outlives `x`\n"
      "    }\n" },
    { "E0600",
      "A unary operator was applied to a type which doesn't support it.\n\n"
      "    double d = 2.0;\n"
      "    int n = ~d;      // error: `~` needs an integer operand\n" },
    { "E0609",
      "Attempted to access a nonexistent field in a struct.\n\n"
      "    struct P { int x; };\n"
      "    struct P p;\n"
      "    p.y = 1;         // error: no field `y` on `struct P`\n" },
    { "E0614",
      "Attempted to dereference a variable which is not a pointer.\n\n"
      "    int x = 5;\n"
      "    int y = *x;      // error: `int` cannot be dereferenced\n" },
};

bool diag_explain(const char *code) {
    for (size_t i = 0; i < sizeof(EXPLANATIONS) / sizeof(EXPLANATIONS[0]); i++) {
        if (strcmp(EXPLANATIONS[i].code, code) == 0) {
            printf("%s", EXPLANATIONS[i].text);
            return true;
        }
    }
    return false;
}
