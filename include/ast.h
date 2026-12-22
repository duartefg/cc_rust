#ifndef COMPILER_AST_H
#define COMPILER_AST_H

#include "arena.h"
#include "lexer.h"
#include "pp.h"
#include "diag.h"
#include <float.h>
#include <stdbool.h>
#include <string.h>

// A `long double` constant: x87 extended precision, as the compiler's own `long double` is
// on x86-64. Kept as its bytes, so that the nodes holding one stay 8-byte aligned.
_Static_assert(LDBL_MANT_DIG == 64, "the host's `long double` must be x87 extended precision");
typedef struct { unsigned char bytes[16]; } LongDouble;

static inline LongDouble ld_make(long double v) {
    LongDouble out;
    memset(&out, 0, sizeof(out));   // The 6 bytes after the 10 of the value
    memcpy(out.bytes, &v, 10);
    return out;
}

static inline long double ld_value(LongDouble v) {
    long double out = 0;
    memcpy(&out, v.bytes, 10);
    return out;
}

// ============================================================================
// 1. C TYPES (integers, floats, void, struct/union T, pointers, arrays, functions, typedefs)
// ============================================================================

typedef enum {
    TYPE_VOID,
    TYPE_BOOL,         // `_Bool`
    TYPE_CHAR,         // `char` and `signed char` (signed on x86_64); `unsigned char` sets is_unsigned
    TYPE_SHORT,
    TYPE_INT,
    TYPE_LONG,         // `long` and `long long`: both 64 bits on x86_64
    TYPE_FLOAT,
    TYPE_DOUBLE,
    TYPE_LONG_DOUBLE,
    TYPE_FLOAT128,     // `__float128` or `_Float128`
    TYPE_INT128,       // `__int128`, signed or not: declarations only
    TYPE_STRUCT,       // `struct T` or `union T`
    TYPE_ENUM,         // `enum T`: an integer type chosen from its values
    TYPE_POINTER,
    TYPE_ARRAY,
    TYPE_FUNCTION,     // `int (int, char *)`: only behind a pointer, or naming a function
    TYPE_TYPEDEF_NAME,
    TYPE_TYPEOF,       // `typeof(T)` or `typeof(expr)`
    TYPE_MODE          // `mode(HI)` or `vector_size(16)` on a declaration: see AstModeAttr
} AstTypeKind;

struct AstExpr;
struct AstField;
struct HirType;

// `packed` or `aligned` from an `__attribute__`: the attributes that change a layout.
// Lists run from the last one written to the first.
// `mode(...)` and `vector_size(N)` on a declaration, which change its type
typedef struct {
    int size;                      // `mode`: the bytes of its scalar, or of each element of a vector mode; 0 for none
    bool is_float;                 // `SF`, `DF`, `TF`
    int count;                     // A vector mode (`V4SF`): its number of elements; else 0
    struct AstExpr *vector_size;   // `vector_size(N)`: the bytes of the vector; else NULL
} AstModeAttr;

// The attributes of a declaration's symbol. `constructor` and `destructor`: the function runs
// before `main`, or after it returns. `weak`: another definition of the symbol replaces this
// one, and it may be missing. `section("name")`: the section it goes in. `alias("target")`:
// it is another name for `target`, defined in the same file.
typedef struct {
    bool is_weak;
    InternedStr section, alias;   // NULL for none
    Span section_span, alias_span;
    bool is_constructor, is_destructor;
    struct AstExpr *ctor_priority, *dtor_priority;   // `constructor(N)`: lower runs first; NULL for none
} AstInitAttrs;

typedef struct AstAttr {
    bool is_packed;            // Else `aligned`
    struct AstExpr *align;     // `aligned(N)`; NULL for plain `aligned`, which means 16
    long long cached_align;    // Set by the type checker on first use; 0 before, -1 if invalid
    bool is_alignas;           // `_Alignas(N)`, where N may be 0 (no change)
    Span span;
    struct AstAttr *next;
} AstAttr;

typedef struct {
    InternedStr name;
    struct AstExpr *value;     // NULL: one more than the previous enumerator
    Span span;
} AstEnumerator;

// An enum. The parser resolves tags to these (with block scope), so every use of
// `enum T` points at its definition.
typedef struct AstEnum {
    InternedStr tag;           // NULL for an anonymous enum
    Span span;
    AstEnumerator *items;
    int count;
    bool is_defined;           // `{ ... }` was seen, not just `enum T`
    bool is_packed;            // `packed`: the smallest type that holds the values
    struct HirType *resolved;  // Set by the type checker at the definition; NULL before
} AstEnum;

typedef struct AstType {
    AstTypeKind kind;
    bool is_const;
    bool is_atomic;                // `_Atomic`
    bool is_complex;               // `_Complex`: `float`, `double` or `long double` only
    bool is_unsigned;              // Integer kinds only
    bool is_twin;                  // `signed char` or `long long`, see HirType
    bool is_union;                 // TYPE_STRUCT: `union T`
    union {
        InternedStr struct_name;   // TYPE_STRUCT: the tag (made up for an anonymous one)
        InternedStr typedef_name;  // TYPE_TYPEDEF_NAME
        AstEnum *enum_def;         // TYPE_ENUM
        struct {
            struct AstType *type;     // NULL for `typeof(expr)`
            struct AstExpr *expr;     // Never evaluated
            struct HirType *resolved; // Type of `expr`: set by the type checker on first use
        } type_of;                 // TYPE_TYPEOF
        struct {
            struct AstType *base;
            AstModeAttr attr;
        } mode;                    // TYPE_MODE
        struct AstType *pointee;   // TYPE_POINTER
        struct {
            struct AstType *elem;
            struct AstExpr *length; // Constant expression (e.g. `10` in `int arr[10]`)
            long long cached_length; // Set by the type checker on first use; 0 before
        } array;
        struct {
            struct AstType *ret;
            struct AstField *params;  // Names may be NULL outside a definition
            int param_count;
            bool is_variadic;
        } func;
    };
} AstType;

// ============================================================================
// 2. EXPRESSIONS
// ============================================================================

typedef enum {
    EXPR_INT_LIT,
    EXPR_FLOAT_LIT,
    EXPR_CHAR_LIT,
    EXPR_STRING_LIT,
    EXPR_IDENT,
    EXPR_UNARY,
    EXPR_INC_DEC,     // ++i, i++, --i or i--
    EXPR_BINARY,      // Also the comma operator
    EXPR_CONDITIONAL, // cond ? then_expr : else_expr
    EXPR_ASSIGN,
    EXPR_CALL,
    EXPR_MEMBER,      // obj.field or ptr->field
    EXPR_INDEX,       // arr[idx]
    EXPR_VA_ARG,      // va_arg(ap, T)
    EXPR_CAST,        // (T)expr
    EXPR_SIZEOF,      // sizeof(T) or sizeof expr
    EXPR_OFFSETOF,    // __builtin_offsetof(T, member.designator[3])
    EXPR_COMPOUND,    // (T){ 1, 2 }
    EXPR_GENERIC,     // _Generic(expr, int: a, default: b)
    EXPR_STMT,        // ({ int x = f(); x + 1; })
    EXPR_INIT_LIST,   // { 1, .x = 2, [3] = 4 }: only as (part of) a variable's initializer
    EXPR_COMPLEX_PART, // `__real__ z` or, with LIT_IMAGINARY in int_lit_flags, `__imag__ z`: unary.operand
    EXPR_LABEL_ADDR   // gcc's `&&label`: the address of a label, `ident`
} AstExprKind;

// One step of a member designator, of `offsetof` or in an initializer: `.field` or `[index]`
typedef struct {
    InternedStr field;             // NULL for `[index]`
    struct AstExpr *index;
    Span span;
} AstDesignator;

// `value`, or `.a[2].b = value`
typedef struct {
    AstDesignator *steps;
    int step_count;                // 0: initializes the next member or element
    struct AstExpr *value;
} AstInitItem;

// Suffix and base of an integer literal, which pick its type (C11 6.4.4.1)
#define INT_LIT_UNSIGNED 1   // `u` / `U` suffix
#define INT_LIT_LONG     2   // `l`, `L`, `ll` or `LL` suffix
#define INT_LIT_LONG_LONG 8  // `ll` or `LL`; INT_LIT_LONG is set as well
#define INT_LIT_NOT_DEC  4   // Hex, octal or binary: may also take an unsigned type
#define LIT_IMAGINARY    16  // `2.0i`, `1.0iF`: an imaginary floating constant; `__imag__`
#define LIT_FLOAT        32  // EXPR_FLOAT_LIT: `f` or `F` suffix
#define LIT_LONG_DOUBLE  64  // EXPR_FLOAT_LIT: `l` or `L` suffix; the value is in ld_val

// `int: value` in `_Generic`
typedef struct {
    AstType *type;                 // NULL for `default`
    struct AstExpr *value;
    Span span;
} AstGenericCase;

typedef struct AstExpr {
    AstExprKind kind;
    Span span;
    int depth;         // Height of this expression tree (1 for a leaf), bounded by the parser
    int type_depth;    // Height of the tallest expression inside its type operand
    int int_lit_flags; // EXPR_INT_LIT: INT_LIT_* bits; EXPR_FLOAT_LIT: LIT_* bits
    size_t str_len;    // EXPR_STRING_LIT: its length, which counts any `\0` inside
    union {
        long long int_val;   // EXPR_INT_LIT: the value's bits (values above LLONG_MAX wrap)
        double float_val;
        LongDouble ld_val;   // EXPR_FLOAT_LIT with LIT_LONG_DOUBLE
        char char_val;
        InternedStr str_val;
        InternedStr ident;

        struct {
            TokenType op;      // TOKEN_MINUS, TOKEN_PLUS, TOKEN_BANG, TOKEN_STAR, TOKEN_AMPERSAND
            struct AstExpr *operand;
        } unary;

        struct {
            TokenType op;      // TOKEN_PLUS_PLUS or TOKEN_MINUS_MINUS
            struct AstExpr *target;
            bool is_prefix;    // `++i`: the value is the new one
        } inc_dec;

        struct {
            TokenType op;      // +, -, *, /, ==, !=, <, <=, >, >=, &&, ||, TOKEN_COMMA
            struct AstExpr *lhs;
            struct AstExpr *rhs;
        } binary;

        struct {
            struct AstExpr *cond;
            struct AstExpr *then_expr;
            struct AstExpr *else_expr;
        } conditional;

        struct {
            TokenType op;      // =, +=, -=, *=, /=
            struct AstExpr *target;
            struct AstExpr *value;
        } assign;

        struct {
            struct AstExpr *callee;
            struct AstExpr **args;
            int arg_count;
        } call;

        struct {
            struct AstExpr *object;
            InternedStr field;
            bool is_arrow;     // true for '->', false for '.'
        } member;

        struct {
            struct AstExpr *array;
            struct AstExpr *index;
        } index;

        struct {
            struct AstExpr *ap;
            struct AstType *type;
        } va_arg;

        struct {
            struct AstType *type;
            struct AstExpr *operand;
        } cast;

        struct {
            AstType *type;
            struct AstExpr *init;     // An EXPR_INIT_LIST
        } compound;

        struct {
            struct AstExpr *operand;  // Never evaluated
            AstGenericCase *cases;
            int count;
            struct AstExpr *picked;   // Set by the type checker
        } generic;

        struct AstStmt *stmt;         // EXPR_STMT: the block

        struct {
            struct AstType *type;     // `sizeof(T)`; NULL for `sizeof expr`
            struct AstExpr *operand;  // `sizeof expr`, never evaluated
            bool is_alignof;          // `_Alignof` (`__alignof__`): the alignment instead
        } size_of;

        struct {
            struct AstType *type;
            AstDesignator *steps;     // The first is always a field
            int step_count;
        } offset_of;

        struct {
            AstInitItem *items;
            int count;
        } init_list;
    };
} AstExpr;

// ============================================================================
// 3. STATEMENTS
// ============================================================================

typedef enum {
    STMT_BLOCK,
    STMT_VAR_DECL,
    STMT_IF,
    STMT_WHILE,
    STMT_FOR,
    STMT_SWITCH,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_RETURN,
    STMT_EXPR,
    STMT_GOTO,
    STMT_LABEL,
    STMT_TAGS,        // Struct, union and enum definitions met in the next statement
    STMT_ASM          // `__asm__("..." : outputs : inputs : clobbers)`
} AstStmtKind;

// An operand of `__asm__`: `[name] "constraint" (expr)`
typedef struct {
    InternedStr name;          // NULL without `[name]`
    struct AstExpr *constraint; // EXPR_STRING_LIT
    struct AstExpr *expr;
    Span span;
} AstAsmOperand;

typedef struct {
    bool is_default;
    bool is_unlabeled;         // Statements before the first label, which only declare names
    AstExpr *value;            // Constant expression; NULL for `default`
    Span span;
    struct AstStmt **stmts;
    int stmt_count;
} AstSwitchCase;

typedef struct AstStmt {
    AstStmtKind kind;
    Span span;
    union {
        struct {
            struct AstStmt **stmts;
            int stmt_count;
            bool is_decl_group;   // `int a, b;`: declarations that share the enclosing scope
        } block;

        struct {
            AstType *type;
            InternedStr name;
            AstExpr *init;            // May be an EXPR_INIT_LIST
            AstAttr *attrs;
            bool is_static;
            bool is_extern;           // Declares a global variable or a function
            bool is_typedef;          // `typedef int Count;`: `type` gets the name `name`
            bool is_thread_local;     // `static __thread int n;`: one per thread
            InternedStr section;      // A `static` one: `section("name")`, or NULL
        } var_decl;

        struct {
            AstExpr *cond;
            struct AstStmt *then_branch;
            struct AstStmt *else_branch;
        } if_stmt;

        struct {
            AstExpr *cond;
            struct AstStmt *body;
            bool is_do;               // `do body while (cond);`
        } while_stmt;

        struct {
            struct AstStmt *init;
            AstExpr *cond;
            AstExpr *step;
            struct AstStmt *body;
        } for_stmt;

        struct {
            AstExpr *value;
        } return_stmt;

        struct {
            AstExpr *expr;
        } expr_stmt;

        struct {
            AstExpr *cond;
            AstSwitchCase *cases;
            int case_count;
        } switch_stmt;

        struct {
            InternedStr label;
            struct AstStmt *body;     // STMT_LABEL: the statement after `label:`, or NULL
            struct AstExpr *target;   // gcc's computed `goto *target;`, whose `label` is NULL
        } jump;                       // STMT_GOTO, STMT_LABEL

        struct {
            struct AstDecl **decls;
            int decl_count;
        } tags;

        struct {
            struct AstExpr *tmpl;      // EXPR_STRING_LIT
            AstAsmOperand *operands;   // The outputs, then the inputs
            int output_count;
            int operand_count;
            struct AstExpr **clobbers; // EXPR_STRING_LIT each
            int clobber_count;
            bool is_basic;             // No `:`: the text is used as it is, without operands
        } asm_stmt;
    };
} AstStmt;

// ============================================================================
// 4. TOP-LEVEL DECLARATIONS (Functions, Structs & Typedefs)
// ============================================================================

// A struct or union member, or a function parameter
typedef struct AstField {
    AstType *type;
    InternedStr name;      // NULL for an unnamed parameter or bit-field
    Span span;
    AstExpr *bit_width;    // Members only: the width of a bit-field, else NULL
    AstAttr *attrs;        // Members only
} AstField;

typedef enum {
    DECL_FUNCTION,
    DECL_STRUCT,      // A struct or union definition
    DECL_ENUM,        // An enum definition
    DECL_TYPEDEF,
    DECL_VAR,         // Global variable
    DECL_STATIC_ASSERT  // `_Static_assert(cond, "message")`, at file scope, in a block or in a struct
} AstDeclKind;

typedef enum {
    STORAGE_NONE,
    STORAGE_EXTERN,
    STORAGE_STATIC
} AstStorage;

typedef struct AstDecl {
    AstDeclKind kind;
    InternedStr name;
    Span span;
    AstStorage storage;    // DECL_FUNCTION, DECL_VAR
    InternedStr asm_name;  // DECL_FUNCTION: symbol from `__asm__("name")`, else NULL
    AstInitAttrs sym;      // DECL_FUNCTION, DECL_VAR: `weak`, `section`, `alias`, `constructor`, ...
    union {
        struct {
            AstType *type;     // TYPE_FUNCTION
            AstStmt *body;     // NULL for a declaration
            bool is_noreturn;  // `_Noreturn` or `__attribute__((noreturn))`
            bool has_volatile; // `volatile` appears in it, maybe through a typedef
        } func;

        struct {
            AstField *fields;
            int field_count;
            bool is_union;
            bool is_anonymous; // `struct { ... }`: `name` is made up
            int pack;          // The `#pragma pack` at its `}`, for every member, or 0
            AstAttr *attrs;
            bool is_transparent;   // `transparent_union`
        } struct_decl;

        AstEnum *enum_def;

        struct {
            AstType *target;
            AstAttr *attrs;
            bool is_transparent;   // `transparent_union` after the name: on the union it names
        } type_def;

        struct {
            AstExpr *cond;
            AstExpr *message;  // EXPR_STRING_LIT, or NULL (C23 allows leaving it out)
        } static_assert_decl;

        struct {
            AstType *type;
            AstExpr *init;     // Constant initializer or EXPR_INIT_LIST, or NULL (zero-initialized)
            AstAttr *attrs;
            bool is_thread_local; // `__thread` or `_Thread_local`: one per thread
        } var;
    };
} AstDecl;

typedef struct {
    AstDecl **decls;
    int decl_count;
} AstTranslationUnit;

// ============================================================================
// 5. PARSER API
// ============================================================================

// Deepest nesting accepted, counting parser recursion (parentheses, nested statements,
// array dimensions), expression tree height, and pointer levels in one type. Later
// passes recurse once per level, so this bounds their stack use too; main() runs the
// compiler on a stack sized for it. Deeper input is a compile error, never a crash.
#define PARSER_MAX_NESTING 10000

// A name in `Parser.typedefs`: a typedef, or a variable that hides an outer typedef of
// that name in its block
typedef struct {
    InternedStr name;
    bool hidden;
} TypedefName;

typedef struct {
    Preprocessor *pp;
    Arena *arena;
    StringInterner *interner;
    DiagEngine *diag;
    Token current;
    Token previous;
    bool had_error;
    bool is_noreturn;   // The declaration being parsed has said so far that the function never returns
    bool saw_transparent;   // `transparent_union` was among the attributes read since it was cleared
    AstInitAttrs init_attrs;  // The symbol attributes read for the declarator being parsed
    bool has_volatile;  // `volatile` appeared in the declaration being parsed, or in a typedef
    AstModeAttr mode;   // `mode(...)` and `vector_size(N)` in the attributes just read
    bool in_typedef;    // It appeared in a typedef, so any later function may use it
    bool panic_mode;
    unsigned long tokens_consumed;   // Lets error recovery loops check that they made progress
    int nesting;                     // Current recursion depth of the parser
    int tallest;                     // Height of the tallest expression so far, see parse_type_of
    bool too_deep;                   // PARSER_MAX_NESTING was exceeded: parsing has stopped

    ArenaVec typedefs;   // TypedefName: names declared with `typedef`, innermost last
    ArenaVec pending;    // AstDecl *: struct and enum definitions met inside a declaration
    ArenaVec enum_tags;  // AstEnum *: tagged enums in scope, innermost last
    size_t enum_scope;   // Where the current block's tags start in `enum_tags`
    int anon_count;      // Anonymous structs and unions so far, to name them
    ArenaVec *nested_cases;   // AstSwitchCase: the `case` labels inside statements of the
                              // innermost `switch`, each `goto` its label; NULL outside one
    int case_labels;          // Labels made for them so far, to name them

    Token next;          // One token of lookahead past `current`, when has_next
    bool has_next;
} Parser;

void parser_init(Parser *p, Preprocessor *pp, Arena *arena,
                 StringInterner *interner, DiagEngine *diag);
AstTranslationUnit *parse_translation_unit(Parser *p);
void ast_print(const AstTranslationUnit *tu);

#endif // COMPILER_AST_H
