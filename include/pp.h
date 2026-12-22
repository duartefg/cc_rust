#ifndef COMPILER_PP_H
#define COMPILER_PP_H

#include "arena.h"
#include "lexer.h"
#include "diag.h"

// Whether `name` is `__builtin_` and a library function gcc also has as a built-in, such
// as `__builtin_memcpy`
bool pp_is_library_builtin(const char *name, size_t len);

// Open `#include` files. Exceeding it is a compile error (it stops unbounded recursion).
#define PP_MAX_INCLUDE_DEPTH 200
// Macros expanding inside macros. Exceeding it is a compile error.
#define PP_MAX_EXPANSION_DEPTH 256

// The set of macro names a token was produced by: a macro is not expanded again inside
// its own expansion (C11 6.10.3.4). Immutable lists, shared between tokens.
typedef struct Hideset {
    InternedStr name;
    struct Hideset *next;
    int len;
} Hideset;

// A token on its way through the preprocessor
typedef struct {
    Token tok;
    Hideset *hs;
    bool is_sentinel;    // Marks the end of a token list being expanded on its own
    bool is_placemarker; // An empty argument next to `##`
} PPToken;

typedef enum {
    MACRO_PLAIN,
    MACRO_FILE,          // __FILE__
    MACRO_LINE,          // __LINE__
    MACRO_COUNTER,       // __COUNTER__
    MACRO_DATE,          // __DATE__
    MACRO_TIME,          // __TIME__
    MACRO_HAS_INCLUDE,   // __has_include
    MACRO_HAS_INCLUDE_NEXT,
    MACRO_HAS_BUILTIN,      // `__has_builtin(__builtin_unreachable)`: whether this compiler has it
    MACRO_HAS_ATTRIBUTE,    // `__has_attribute(packed)`: whether it is honored, or safe to ignore
    MACRO_HAS_FEATURE,      // `__has_feature(x)` and `__has_extension(x)`: the C11 features it has
    MACRO_PRAGMA,        // _Pragma
} MacroKind;

typedef struct {
    InternedStr name;
    MacroKind kind;
    bool is_defined;     // false after `#undef`: the table keeps the slot
    bool is_function_like;
    bool is_variadic;    // The last parameter takes the `...` arguments
    InternedStr *params;
    int param_count;
    Token *body;
    int *body_param;     // Per body token: index of the parameter it names, or -1
    int body_count;
} Macro;

typedef struct {
    bool active;        // Tokens in this branch are emitted
    bool parent_active; // The enclosing branch is emitted
    bool seen_true;     // A branch of this #if chain was taken
    bool seen_else;     // `#else` seen: no further `#elif` or `#else`
    Span span;          // The opening directive, for "unterminated" errors
} CondFrame;

typedef struct {
    Lexer lexer;
    InternedStr path;   // As shown in diagnostics and `__FILE__`
    InternedStr dir;    // Searched first by `#include "..."`, with a trailing '/' (or "")
    int search_index;   // Search directory it was found in, or -1 (for `#include_next`)
    bool is_system;     // From a system directory, or included next to such a file
    Span call_site;     // The `#include` that opened it (file NULL for the main file)
    int cond_base;      // Conditional depth when it was opened
} PPFile;

typedef struct {
    InternedStr name;
    Macro *macro;
} MacroSlot;

typedef struct {
    int pack;
    InternedStr name;   // `#pragma pack(push, name)`, or NULL
} PackEntry;

typedef struct {
    Arena *arena;
    StringInterner *interner;
    DiagEngine *diag;

    PPFile files[PP_MAX_INCLUDE_DEPTH];
    int file_top;               // Index of the file being read, -1 at the end

    ArenaVec queue;             // PPToken stack of tokens to read before the file: last is next

    MacroSlot *macros;          // Open-addressing table keyed by the interned name
    size_t macro_cap;
    size_t macro_count;

    CondFrame *cond_stack;      // Open `#if` blocks
    int cond_top;
    int cond_cap;

    ArenaVec include_dirs;      // InternedStr: `-I` dirs, then the built-in and system dirs
    int first_system_dir;       // Where the built-in and system ones start in `include_dirs`
    ArenaVec once_files;        // InternedStr paths seen with `#pragma once`
    int pack;                   // `#pragma pack(N)`: the largest alignment of struct members, or 0
    ArenaVec pack_stack;        // PackEntry: what `#pragma pack(push)` saved
    ArenaVec command_line;      // char: `#define`/`#undef` lines from -D and -U
    bool started;

    int counter;
    int arg_depth;              // Nested macro-argument expansions in progress

    // Interned names compared on every token
    InternedStr s_defined, s_va_args;
} Preprocessor;

void pp_init(Preprocessor *pp, Arena *arena, StringInterner *interner,
             DiagEngine *diag, const char *filename, const char *source);
// Before the first token is read: `-I dir`, `-D name[=value]`, `-U name`
void pp_add_include_dir(Preprocessor *pp, const char *dir);
void pp_define(Preprocessor *pp, const char *definition);
void pp_undef(Preprocessor *pp, const char *name);
Token pp_next_token(Preprocessor *pp);
// The `#pragma pack` in effect for the tokens read so far: the largest alignment of struct
// members, or 0 for none
int pp_pack(const Preprocessor *pp);

// The headers the compiler provides itself (stddef.h, stdarg.h, ...): NULL if `name` is not one
const char *builtin_header(const char *name);

#endif // COMPILER_PP_H
