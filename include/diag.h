#ifndef COMPILER_DIAG_H
#define COMPILER_DIAG_H

#include "arena.h"
#include "lexer.h"
#include <stdbool.h>

#define DIAG_MAX_SOURCES 128

typedef enum {
    DIAG_ERROR,
    DIAG_WARNING,
    DIAG_NOTE
} DiagLevel;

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
} DiagEngine;

void diag_init(DiagEngine *diag, bool use_color);
void diag_register_source(DiagEngine *diag, InternedStr filename, const char *source);
void diag_emit(DiagEngine *diag, DiagLevel level, Span span,
               const char *message, const char *label);

#endif // COMPILER_DIAG_H
