#ifndef COMPILER_DIAG_H
#define COMPILER_DIAG_H

#include "arena.h"
#include "lexer.h"
#include <stdbool.h>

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
    SourceFile *files;      // Every file read: the source, its headers and the built-in text
    int file_count;
    int file_cap;
    int error_count;
    int warning_count;
    bool use_color;
} DiagEngine;

void diag_init(DiagEngine *diag, bool use_color);
void diag_free(DiagEngine *diag);
void diag_register_source(DiagEngine *diag, InternedStr filename, const char *source);
void diag_emit(DiagEngine *diag, DiagLevel level, Span span,
               const char *message, const char *label);

#endif // COMPILER_DIAG_H
