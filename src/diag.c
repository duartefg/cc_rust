#include "diag.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ANSI_RESET   "\033[0m"
#define ANSI_BOLD    "\033[1m"
#define ANSI_RED     "\033[1;31m"
#define ANSI_YELLOW  "\033[1;33m"
#define ANSI_BLUE    "\033[1;34m"
#define ANSI_CYAN    "\033[1;36m"

void diag_init(DiagEngine *diag, bool use_color) {
    memset(diag, 0, sizeof(DiagEngine));
    diag->use_color = use_color;
}

void diag_register_source(DiagEngine *diag, InternedStr filename, const char *source) {
    if (!filename || !source) return;
    for (int i = 0; i < diag->file_count; i++) {
        if (diag->files[i].filename == filename) {
            diag->files[i].source = source;
            return;
        }
    }
    if (diag->file_count == diag->file_cap) {
        int cap = diag->file_cap ? diag->file_cap * 2 : 32;
        SourceFile *grown = xrealloc(diag->files, sizeof(SourceFile) * (size_t)cap);
        if (!grown) return;   // Diagnostics for this file will lack a source snippet
        diag->files = grown;
        diag->file_cap = cap;
    }
    diag->files[diag->file_count].filename = filename;
    diag->files[diag->file_count].source = source;
    diag->file_count++;
}

void diag_free(DiagEngine *diag) {
    free(diag->files);
    diag->files = NULL;
    diag->file_count = diag->file_cap = 0;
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

static void print_snippet(const DiagEngine *diag, const char *filename,
                          int line, const char *tok_start, int tok_len,
                          const char *caret_color, const char *label) {
    const char *c_blue  = diag->use_color ? ANSI_BLUE  : "";
    const char *c_reset = diag->use_color ? ANSI_RESET : "";
    const char *c_caret = diag->use_color ? caret_color : "";

    const char *source = diag_find_source(diag, filename);
    const char *line_start = NULL;
    int line_len = 0;

    if (!find_line_bounds(source, line, &line_start, &line_len)) {
        return;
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
}

void diag_emit(DiagEngine *diag, DiagLevel level, Span span,
               const char *message, const char *label) {
    const char *level_str = "error";
    const char *level_color = ANSI_RED;

    if (level == DIAG_WARNING) {
        level_str = "warning";
        level_color = ANSI_YELLOW;
        diag->warning_count++;
    } else if (level == DIAG_NOTE) {
        level_str = "note";
        level_color = ANSI_CYAN;
    } else {
        diag->error_count++;
    }

    const char *c_level = diag->use_color ? level_color : "";
    const char *c_bold  = diag->use_color ? ANSI_BOLD   : "";
    const char *c_reset = diag->use_color ? ANSI_RESET  : "";

    // Top-level header: error: <message>
    fprintf(stderr, "%s%s%s:%s %s%s%s\n",
            c_level, level_str, c_reset,
            c_bold, message, c_reset, "");

    // Primary span snippet
    print_snippet(diag, span.file, span.line, span.start, span.length, level_color, label);

    // If this token came from a #define macro or #include, emit a rustc-style expansion note
    if (span.expanded_from_file && span.expanded_from_line > 0) {
        const char *c_cyan = diag->use_color ? ANSI_CYAN : "";
        fprintf(stderr, "  %snote:%s in this expansion of macro or included header\n",
                c_cyan, c_reset);
        print_snippet(diag, span.expanded_from_file, span.expanded_from_line,
                      NULL, 0, ANSI_CYAN, "expanded from here");
    }

    fprintf(stderr, "\n");
}
