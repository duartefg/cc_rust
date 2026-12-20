#ifndef COMPILER_PP_H
#define COMPILER_PP_H

#include "arena.h"
#include "lexer.h"
#include "diag.h"

#define PP_MAX_MACRO_PARAMS 32
#define PP_MAX_INCLUDE_DEPTH 32
#define PP_MAX_IF_DEPTH 64

typedef struct {
    bool active;        // True if tokens in this branch should be emitted
    bool seen_true;     // True if any branch in this #if/#else chain was taken
    bool seen_else;     // Prevents duplicate #else in the same block
} CondFrame;

typedef struct {
    InternedStr name;
    bool is_function_like;
    InternedStr *params;
    int param_count;
    Token *body;
    int body_count;
    bool is_expanding;
} Macro;

typedef enum {
    SRC_FILE,
    SRC_MACRO
} SourceKind;

typedef struct {
    SourceKind kind;
    Lexer lexer;
    Token *tokens;
    int token_count;
    int token_index;
    Macro *active_macro;
    Span call_site;
} InputSource;

typedef struct {
    Arena *arena;
    StringInterner *interner;
    DiagEngine *diag;
    const char *base_dir;       // Directory of the root input .c file (e.g. "examples/")
    InputSource stack[PP_MAX_INCLUDE_DEPTH];
    int stack_top;
    Macro *macros;
    int macro_count;
    int macro_capacity;
    CondFrame cond_stack[PP_MAX_IF_DEPTH];
    int cond_top;
} Preprocessor;

void pp_init(Preprocessor *pp, Arena *arena, StringInterner *interner,
             DiagEngine *diag, const char *filename, const char *source);
Token pp_next_token(Preprocessor *pp);

#endif // COMPILER_PP_H
