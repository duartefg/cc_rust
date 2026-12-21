#ifndef COMPILER_AST_H
#define COMPILER_AST_H

#include "arena.h"
#include "lexer.h"
#include "pp.h"
#include "diag.h"
#include <stdbool.h>

// ============================================================================
// 1. C TYPES (integers, floats, void, struct T, pointers T*, arrays T[N], typedefs)
// ============================================================================

typedef enum {
    TYPE_VOID,
    TYPE_CHAR,         // `char` and `signed char` (signed on x86_64); `unsigned char` sets is_unsigned
    TYPE_SHORT,
    TYPE_INT,
    TYPE_LONG,         // `long` and `long long`: both 64 bits on x86_64
    TYPE_FLOAT,
    TYPE_DOUBLE,
    TYPE_STRUCT,
    TYPE_POINTER,
    TYPE_ARRAY,
    TYPE_TYPEDEF_NAME
} AstTypeKind;

typedef struct AstType {
    AstTypeKind kind;
    bool is_const;
    bool is_unsigned;              // Integer kinds only
    union {
        InternedStr struct_name;   // TYPE_STRUCT
        InternedStr typedef_name;  // TYPE_TYPEDEF_NAME
        struct AstType *pointee;   // TYPE_POINTER
        struct {
            struct AstType *elem;
            int length;            // Fixed array length (e.g. 10 in `int arr[10]`)
        } array;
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
    EXPR_POST_INC,    // i++ or i--
    EXPR_BINARY,
    EXPR_ASSIGN,
    EXPR_CALL,
    EXPR_MEMBER,      // obj.field or ptr->field
    EXPR_INDEX,       // arr[idx]
    EXPR_VA_ARG,      // va_arg(ap, T)
    EXPR_CAST,        // (T)expr
    EXPR_SIZEOF       // sizeof(T) or sizeof expr
} AstExprKind;

// Suffix and base of an integer literal, which pick its type (C11 6.4.4.1)
#define INT_LIT_UNSIGNED 1   // `u` / `U` suffix
#define INT_LIT_LONG     2   // `l`, `L`, `ll` or `LL` suffix
#define INT_LIT_NOT_DEC  4   // Hex, octal or binary: may also take an unsigned type

typedef struct AstExpr {
    AstExprKind kind;
    Span span;
    int depth;         // Height of this expression tree (1 for a leaf), bounded by the parser
    int int_lit_flags; // EXPR_INT_LIT: INT_LIT_* bits
    union {
        long long int_val;   // EXPR_INT_LIT: the value's bits (values above LLONG_MAX wrap)
        double float_val;
        char char_val;
        InternedStr str_val;
        InternedStr ident;

        struct {
            TokenType op;      // TOKEN_MINUS, TOKEN_BANG, TOKEN_STAR, TOKEN_AMPERSAND
            struct AstExpr *operand;
        } unary;

        struct {
            TokenType op;      // TOKEN_PLUS_PLUS or TOKEN_MINUS_MINUS
            struct AstExpr *target;
        } post_inc;

        struct {
            TokenType op;      // +, -, *, /, ==, !=, <, <=, >, >=, &&, ||
            struct AstExpr *lhs;
            struct AstExpr *rhs;
        } binary;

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
            struct AstType *type;     // `sizeof(T)`; NULL for `sizeof expr`
            struct AstExpr *operand;  // `sizeof expr`, never evaluated
        } size_of;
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
    STMT_EXPR
} AstStmtKind;

typedef struct {
    bool is_default;
    long long case_val;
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
        } block;

        struct {
            AstType *type;
            InternedStr name;
            AstExpr *init;
        } var_decl;

        struct {
            AstExpr *cond;
            struct AstStmt *then_branch;
            struct AstStmt *else_branch;
        } if_stmt;

        struct {
            AstExpr *cond;
            struct AstStmt *body;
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
    };
} AstStmt;

// ============================================================================
// 4. TOP-LEVEL DECLARATIONS (Functions, Structs & Typedefs)
// ============================================================================

typedef struct {
    AstType *type;
    InternedStr name;
    Span span;
} AstField;

typedef enum {
    DECL_FUNCTION,
    DECL_STRUCT,
    DECL_TYPEDEF,
    DECL_VAR          // Global variable
} AstDeclKind;

typedef struct AstDecl {
    AstDeclKind kind;
    InternedStr name;
    Span span;
    union {
        struct {
            AstType *return_type;
            AstField *params;
            int param_count;
            bool is_variadic;  // Declared with a trailing `...`
            AstStmt *body;
        } func;

        struct {
            AstField *fields;
            int field_count;
        } struct_decl;

        AstType *typedef_target;

        struct {
            AstType *type;
            AstExpr *init;     // Constant initializer, or NULL (zero-initialized)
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

typedef struct {
    Preprocessor *pp;
    Arena *arena;
    StringInterner *interner;
    DiagEngine *diag;
    Token current;
    Token previous;
    bool had_error;
    bool panic_mode;
    unsigned long tokens_consumed;   // Lets error recovery loops check that they made progress
    int nesting;                     // Current recursion depth of the parser
    bool too_deep;                   // PARSER_MAX_NESTING was exceeded: parsing has stopped

    ArenaVec typedefs;   // InternedStr names declared with `typedef`
} Parser;

void parser_init(Parser *p, Preprocessor *pp, Arena *arena,
                 StringInterner *interner, DiagEngine *diag);
AstTranslationUnit *parse_translation_unit(Parser *p);
void ast_print(const AstTranslationUnit *tu);

#endif // COMPILER_AST_H
