#ifndef COMPILER_HIR_H
#define COMPILER_HIR_H

#include "arena.h"
#include "ast.h"
#include "diag.h"
#include <stdbool.h>
#include <stddef.h>

// ============================================================================
// 1. CANONICAL HIR TYPES & STRUCT LAYOUTS
// ============================================================================

typedef enum {
    HIR_TY_ERROR,   // Poison type to prevent cascading errors
    HIR_TY_VOID,
    HIR_TY_CHAR,
    HIR_TY_INT,
    HIR_TY_FLOAT,
    HIR_TY_DOUBLE,
    HIR_TY_POINTER,
    HIR_TY_ARRAY,
    HIR_TY_STRUCT
} HirTypeKind;

typedef struct HirType HirType;

typedef struct {
    InternedStr name;
    HirType *type;
    size_t offset;      // Byte offset inside the struct
    Span span;
} HirField;

typedef struct {
    InternedStr name;
    HirField *fields;
    int field_count;
    size_t size;        // Total byte size including alignment padding
    size_t align;       // Required alignment in bytes
    bool is_complete;   // True once body has been resolved
    Span span;
} HirStructDef;

struct HirType {
    HirTypeKind kind;
    bool is_const;
    size_t size;
    size_t align;
    union {
        HirType *pointee;          // HIR_TY_POINTER
        HirStructDef *struct_def;  // HIR_TY_STRUCT
        struct {
            HirType *elem;
            int length;
        } array;                   // HIR_TY_ARRAY
    };
};

// ============================================================================
// 2. TYPE-ANNOTATED HIR EXPRESSIONS & STATEMENTS
// ============================================================================

typedef enum {
    HIR_EXPR_INT_LIT,
    HIR_EXPR_FLOAT_LIT,
    HIR_EXPR_STRING_LIT,
    HIR_EXPR_VAR,
    HIR_EXPR_ADDR_OF,     // &place
    HIR_EXPR_DEREF,       // *ptr
    HIR_EXPR_UNARY,       // -x, !x
    HIR_EXPR_BINARY,      // lhs op rhs
    HIR_EXPR_ASSIGN,      // target = value
    HIR_EXPR_CALL,        // fn(args...)
    HIR_EXPR_FIELD        // base.field (after lowering ptr->field to (*ptr).field)
} HirExprKind;

typedef struct HirExpr {
    HirExprKind kind;
    HirType *type;        // Every HIR expression carries its resolved type!
    Span span;
    bool is_lvalue;
    int bounds_len;       // HIR_EXPR_BINARY `arr + idx` from `arr[idx]` on `T[N]`: N (else 0)
    union {
        long long int_val;
        double float_val;
        InternedStr str_val;
        struct {
            InternedStr name;
            uint32_t local_id; // Unique slot ID for MIR/borrow checker
        } var;

        struct {
            TokenType op;
            struct HirExpr *operand;
        } unary;

        struct {
            TokenType op;
            struct HirExpr *lhs;
            struct HirExpr *rhs;
        } binary;

        struct {
            TokenType op;
            struct HirExpr *target;
            struct HirExpr *value;
        } assign;

        struct {
            InternedStr func_name;
            struct HirExpr **args;
            int arg_count;
        } call;

        struct {
            struct HirExpr *base;
            HirField *field;
        } field;
    };
} HirExpr;

typedef enum {
    HIR_STMT_BLOCK,
    HIR_STMT_LOCAL_DECL,
    HIR_STMT_IF,
    HIR_STMT_WHILE,
    HIR_STMT_SWITCH,
    HIR_STMT_BREAK,
    HIR_STMT_CONTINUE,
    HIR_STMT_RETURN,
    HIR_STMT_EXPR
} HirStmtKind;

typedef struct {
    bool is_default;
    long long case_val;
    Span span;
    struct HirStmt **stmts;
    int stmt_count;
} HirSwitchCase;

typedef struct HirStmt {
    HirStmtKind kind;
    Span span;
    union {
        struct {
            struct HirStmt **stmts;
            int stmt_count;
        } block;

        struct {
            InternedStr name;
            uint32_t local_id;
            HirType *type;
            HirExpr *init;
            Span name_span;
        } local_decl;

        struct {
            HirExpr *cond;
            struct HirStmt *then_branch;
            struct HirStmt *else_branch;
        } if_stmt;

        struct {
            HirExpr *cond;
            struct HirStmt *body;
            struct HirStmt *step; // Non-NULL when desugared from `for (init; cond; step)`
        } while_stmt;

        struct {
            HirExpr *cond;
            HirSwitchCase *cases;
            int case_count;
        } switch_stmt;

        struct {
            HirExpr *value;
        } return_stmt;

        struct {
            HirExpr *expr;
        } expr_stmt;
    };
} HirStmt;

typedef struct {
    InternedStr name;
    uint32_t local_id;
    HirType *type;
    Span span;
} HirParam;

typedef struct {
    InternedStr name;
    HirType *return_type;
    HirParam *params;
    int param_count;
    uint32_t local_count; // Total locals + params in function (for MIR slots)
    HirStmt *body;
    Span span;
} HirFunction;

typedef struct {
    HirStructDef **structs;
    int struct_count;
    HirFunction **functions;
    int function_count;
} HirModule;

// ============================================================================
// 3. TYPE CHECKER API
// ============================================================================

HirModule *typeck_lower_ast(const AstTranslationUnit *tu, Arena *hir_arena,
                            StringInterner *interner, DiagEngine *diag);
void hir_print(const HirModule *mod);

#endif // COMPILER_HIR_H
