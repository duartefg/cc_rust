#ifndef COMPILER_DIAG_H
#define COMPILER_DIAG_H

#include "arena.h"
#include "lexer.h"
#include <stdbool.h>

#define DIAG_MAX_SOURCES 128
#define DIAG_MAX_CODES   32

typedef enum {
    DIAG_ERROR,
    DIAG_WARNING,
    DIAG_NOTE,
    DIAG_HELP
} DiagLevel;

// rustc-style lints. Each has a default level that `-A`/`-W`/`-D` can override.
typedef enum {
    LINT_UNUSED_VARIABLES,     // warn: local or parameter never read
    LINT_UNUSED_ASSIGNMENTS,   // warn: value assigned is never read
    LINT_UNREACHABLE_CODE,     // warn: statement after `return`/`break`/`continue`
    LINT_DEAD_CODE,            // warn: function never called from `main`
    LINT_OVERFLOWING_LITERALS, // deny: integer literal out of range for its type
    LINT_ARITHMETIC_OVERFLOW,  // deny: constant expression overflows
    LINT_UNCONDITIONAL_PANIC,  // deny: constant division by zero / out-of-bounds index
    LINT_COUNT
} LintId;

typedef enum {
    LINT_LEVEL_ALLOW,
    LINT_LEVEL_WARN,
    LINT_LEVEL_DENY
} LintLevel;

typedef struct {
    InternedStr filename;
    const char *source;
} SourceFile;

typedef struct {
    SourceFile files[DIAG_MAX_SOURCES];
    int file_count;
    int error_count;
    int warning_count;
    bool use_color;

    LintLevel lint_levels[LINT_COUNT];
    bool lint_from_cli[LINT_COUNT];   // Level was set by `-A/-W/-D <lint>`
    bool lint_noted[LINT_COUNT];      // "`#[warn(..)]` on by default" note already printed
    bool deny_warnings;               // `-D warnings`

    const char *codes[DIAG_MAX_CODES]; // Distinct error codes emitted (for the summary)
    int code_count;
} DiagEngine;

void diag_init(DiagEngine *diag, bool use_color);
void diag_register_source(DiagEngine *diag, InternedStr filename, const char *source);

// 1-based column of `span` within its line, or 1 if the source is unknown
int diag_column(const DiagEngine *diag, Span span);

void diag_emit(DiagEngine *diag, DiagLevel level, Span span,
               const char *message, const char *label);

// Like `diag_emit`, with an optional rustc error code (`E0382`) and optional
// `= note:` / `= help:` footer lines. Any of `code`, `note`, `help` may be NULL.
void diag_emit_full(DiagEngine *diag, DiagLevel level, const char *code, Span span,
                    const char *message, const char *label,
                    const char *note, const char *help);

// Emits a lint at its configured level. Returns false when the lint is allowed.
bool diag_lint(DiagEngine *diag, LintId lint, Span span, const char *message,
               const char *label, const char *help);

// Parses `unused_variables` / `unused-variables` (and `warnings` for -D/-W/-A)
bool diag_set_lint_level(DiagEngine *diag, const char *name, LintLevel level);
const char *diag_lint_name(LintId lint);

// rustc-style trailer: "warning: N warnings emitted", "error: aborting due to ...",
// and "For more information about this error, try `cc_rust --explain EXXXX`."
void diag_print_summary(const DiagEngine *diag);

// Prints the long-form explanation of an error code. Returns false if unknown.
bool diag_explain(const char *code);

#endif // COMPILER_DIAG_H
