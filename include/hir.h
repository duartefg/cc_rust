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
    HIR_TY_BOOL,    // `_Bool`: 0 or 1, and unsigned
    HIR_TY_CHAR,    // Integer kinds, by rank; `is_unsigned` gives their signedness
    HIR_TY_SHORT,
    HIR_TY_INT,
    HIR_TY_LONG,
    HIR_TY_FLOAT,
    HIR_TY_DOUBLE,
    HIR_TY_LONG_DOUBLE, // Declarations only: no value of it can be computed yet
    HIR_TY_FLOAT128,    // `__float128`: declarations only, as `long double`
    HIR_TY_INT128,      // `__int128` or `mode(TI)`, signed or not: declarations only
    HIR_TY_VECTOR,      // `vector_size(N)` or `mode(V4SF)`: `array.length` of `array.elem`; declarations only
    HIR_TY_POINTER,
    HIR_TY_ARRAY,
    HIR_TY_STRUCT,  // A struct or a union
    HIR_TY_FUNC     // A function type; values only point to one (`int (*)(int)`)
} HirTypeKind;

typedef struct HirType HirType;

typedef struct {
    InternedStr name;   // NULL for an anonymous struct or union, whose members act as this struct's
    HirType *type;
    size_t offset;      // Byte offset inside the struct (a bit-field's storage unit)
    int bit_width;      // Bit-fields: their width, else 0
    int bit_offset;     // Bit-fields: the first bit inside the unit at `offset`
    Span span;
} HirField;

typedef struct {
    InternedStr name;   // The tag; made up for an anonymous struct
    HirField *fields;
    int field_count;
    size_t size;        // Total byte size including alignment padding
    size_t align;       // Required alignment in bytes
    bool is_union;      // All fields at offset 0
    bool is_anonymous;
    bool in_block;          // Defined in a function, where it may hide a tag of the same name
    bool is_defined;    // A definition `struct T { ... }` was seen
    bool is_complete;   // True once body has been resolved
    bool is_complex;       // `T _Complex`: the real part, then the imaginary one, of type T
    bool is_transparent;   // `transparent_union`: a parameter of it takes a value of any member's type
    Span span;
    // Types naming this struct that were made before it was complete, to be given its size
    struct HirType **sized_later;
    int sized_later_count, sized_later_cap;
} HirStructDef;

struct HirType {
    HirTypeKind kind;
    bool is_const;
    bool is_atomic;     // `_Atomic`: assignments and `++` change it atomically
    bool is_unsigned;   // Integer kinds only
    bool is_twin;       // `signed char` or `long long`: the same as `char` or `long`, except to `_Generic`
    size_t size;
    size_t align;
    union {
        HirType *pointee;          // HIR_TY_POINTER
        HirStructDef *struct_def;  // HIR_TY_STRUCT
        struct {
            HirType *elem;
            int length;
        } array;                   // HIR_TY_ARRAY, HIR_TY_VECTOR
        struct {
            HirType *ret;
            HirType **params;      // Adjusted: arrays and functions become pointers
            int param_count;
            bool is_variadic;
        } func;                    // HIR_TY_FUNC
    };
};

static inline bool hir_is_integer(const HirType *t) {
    return t && (t->kind == HIR_TY_BOOL || t->kind == HIR_TY_CHAR || t->kind == HIR_TY_SHORT ||
                 t->kind == HIR_TY_INT || t->kind == HIR_TY_LONG);
}

// Truncates `v` to the width of integer type `t`, then sign- or zero-extends it back
// to 64 bits. Every integer constant is kept in this form, the same one the code
// generator keeps values in `%rax`; `unsigned long` values above LLONG_MAX are negative.
// Any value but 0 becomes 1 as a `_Bool`.
static inline long long hir_int_normalize(const HirType *t, unsigned long long v) {
    if (t->kind == HIR_TY_BOOL) return v != 0;
    int bits = (int)t->size * 8;
    if (bits <= 0 || bits >= 64) return (long long)v;
    unsigned long long mask = (1ULL << bits) - 1;
    v &= mask;
    if (!t->is_unsigned && (v >> (bits - 1))) v |= ~mask;
    return (long long)v;
}

// ============================================================================
// 2. TYPE-ANNOTATED HIR EXPRESSIONS & STATEMENTS
// ============================================================================

typedef enum {
    HIR_EXPR_INT_LIT,
    HIR_EXPR_FLOAT_LIT,
    HIR_EXPR_STRING_LIT,
    HIR_EXPR_VAR,
    HIR_EXPR_FUNC,        // A function's address: `var.name`, and the symbol `var.link_name`
    HIR_EXPR_ADDR_OF,     // &place
    HIR_EXPR_DEREF,       // *ptr
    HIR_EXPR_UNARY,       // -x, !x
    HIR_EXPR_BINARY,      // lhs op rhs
    HIR_EXPR_COMMA,       // binary.lhs, binary.rhs: evaluate both, the value is the second
    HIR_EXPR_CONDITIONAL, // cond ? then_expr : else_expr, both arms of the result type
    HIR_EXPR_ASSIGN,      // target = value
    HIR_EXPR_CALL,        // fn(args...)
    HIR_EXPR_FIELD,       // base.field (after lowering ptr->field to (*ptr).field)
    HIR_EXPR_CAST,        // Implicit numeric conversion of `unary.operand` to `type`
    HIR_EXPR_VA_START,    // va_start(unary.operand): initialize a `va_list`
    HIR_EXPR_VA_ARG,      // va_arg(unary.operand, type): fetch the next variadic argument
    HIR_EXPR_VA_END,      // va_end(unary.operand): no-op on x86_64
    HIR_EXPR_VA_COPY,   // va_copy(binary.lhs, binary.rhs)
    HIR_EXPR_COMPOUND,    // `(T){ ... }`: a local without a name, set when this is evaluated
    HIR_EXPR_STMT,        // `({ ... })`: runs `block`, and gives `block.value`, if not NULL
    HIR_EXPR_COMPLEX,     // A complex value from its parts: binary.lhs + binary.rhs * i, both of its element type
    HIR_EXPR_LABEL_ADDR,  // `&&label`: `var.name` is the label, `var.link_name` its assembly symbol
} HirExprKind;

// How an operand of `__asm__` is passed
typedef enum {
    ASM_REG,    // In a register: the call's argument is its value, or its address for an output
    ASM_MEM,    // In memory, `(%reg)`: the argument is its address
    ASM_IMM     // A constant, `$5`: in `imm`
} HirAsmKind;

typedef struct {
    HirAsmKind kind;
    int fixed_reg;       // ASM_REG: the register its constraint names (0 is %rax, as x86 numbers them), or -1
    int match;           // An input that shares the register of this output, as in "0"; else -1
    bool is_output;
    bool is_readwrite;   // "+r": the output's value goes in too
    InternedStr name;    // `[name]`, or NULL
    int size;            // Bytes of the value: picks %al, %ax, %eax or %rax
    long long imm;
} HirAsmOperand;

// A gcc built-in for atomic operations: `__atomic_*` and `__sync_*`. It is a call to the
// built-in, which the safety checks see as a function without a body, and codegen expands.
typedef enum {
    ATOMIC_NONE = 0,
    ATOMIC_LOAD_N,         // (p, order) -> *p
    ATOMIC_STORE_N,        // (p, value, order)
    ATOMIC_EXCHANGE_N,     // (p, value, order) -> the old *p
    ATOMIC_CMPXCHG_N,      // (p, expected *, desired, weak, order, order) -> whether it was set
    ATOMIC_LOAD,           // (p, result *, order): any type of 1, 2, 4 or 8 bytes
    ATOMIC_STORE,          // (p, value *, order)
    ATOMIC_EXCHANGE,       // (p, value *, result *, order)
    ATOMIC_CMPXCHG,        // (p, expected *, desired *, weak, order, order) -> whether it was set
    ATOMIC_FETCH_ADD, ATOMIC_FETCH_SUB, ATOMIC_FETCH_AND,   // (p, value[, order]) -> the old *p
    ATOMIC_FETCH_OR, ATOMIC_FETCH_XOR, ATOMIC_FETCH_NAND,
    ATOMIC_ADD_FETCH, ATOMIC_SUB_FETCH, ATOMIC_AND_FETCH,   // (p, value[, order]) -> the new *p
    ATOMIC_OR_FETCH, ATOMIC_XOR_FETCH, ATOMIC_NAND_FETCH,
    ATOMIC_TEST_AND_SET,   // (p, order) -> whether the byte at p was set; sets it
    ATOMIC_CLEAR,          // (p, order): clears the byte at p
    ATOMIC_FENCE,          // (order)
    ATOMIC_SIGNAL_FENCE,   // (order): nothing to do, as code is not moved across calls
    ATOMIC_BOOL_CAS,       // (p, old, new) -> whether it was set
    ATOMIC_VAL_CAS,        // (p, old, new) -> the old *p
    ATOMIC_RELEASE,        // (p): stores 0
    ATOMIC_ASSIGN          // (p, value) -> value: `x = value` to an `_Atomic` `x`
} HirAtomicOp;

// `__asm__` in a function. It is a call (to `__asm__`) whose arguments are the operands,
// so that the analyses treat it as one: it borrows them, and writes through the outputs.
typedef struct HirAsm {
    const char *tmpl;
    size_t tmpl_len;
    HirAsmOperand *operands;   // The outputs, then the inputs, as the call's arguments
    int operand_count;
    unsigned clobbers;         // Bit r: register r is changed by the text
    bool is_basic;             // Text without operands, which is used as it is
} HirAsm;

typedef struct HirExpr {
    HirExprKind kind;
    HirType *type;        // Every HIR expression carries its resolved type!
    Span span;
    bool is_lvalue;
    size_t str_len;       // HIR_EXPR_STRING_LIT: its length, which counts any `\0` inside
    union {
        long long int_val;    // Bits of the value, normalized to its type (see hir_int_normalize)
        double float_val;
        LongDouble ld_val;    // HIR_EXPR_FLOAT_LIT of type `long double`
        InternedStr str_val;
        struct {
            InternedStr name;
            uint32_t local_id; // Unique slot ID for MIR/borrow checker (locals only)
            bool is_global;    // A global variable, addressed by `name`
            bool is_thread_local; // A global with one copy per thread (`__thread`)
            InternedStr link_name; // The symbol of a function or global variable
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
            struct HirExpr *cond;
            struct HirExpr *then_expr;
            struct HirExpr *else_expr;
            int known;         // The condition is constant: 1 or 2 is the arm it picks, else 0
        } conditional;

        struct HirStmt *compound;   // The HIR_STMT_LOCAL_DECL of its variable

        struct {
            struct HirStmt *body;   // A HIR_STMT_BLOCK
            struct HirExpr *value;  // The last statement, evaluated in the scope of `body`, or NULL
        } block;

        struct {
            TokenType op;
            struct HirExpr *target;
            struct HirExpr *value;
            bool yields_old;   // `x++`: the value is the one before; else the one stored
            bool is_step;      // `x++`, `++x`: a pointer's value is only borrowed from `x`
            bool is_unused;    // The value is not used
            struct HirType *op_type;   // `t op= v` with a complex `t` or `v`: the type `t op v` has
        } assign;

        struct {
            struct HirExpr *callee; // The function pointer to call through; NULL for a call by name
            InternedStr func_name;  // "" when called through a pointer
            InternedStr link_name; // The symbol to call: `func_name` unless `__asm__` renamed it
            struct HirExpr **args;
            int arg_count;
            int fixed_arg_count;   // Args past this index were passed through `...`
            bool has_varargs;
            bool is_noreturn;      // The function is declared never to return
            const struct HirAsm *asm_info; // `__asm__`, which this call stands for; else NULL
            int atomic_op;         // A HirAtomicOp, for a built-in such as `__atomic_load_n`
        } call;

        struct {
            struct HirExpr *base;
            HirField *field;
        } field;
    };
} HirExpr;

// One value of an initializer list: `value` goes `offset` bytes into the variable. A string
// that fills a `char` array has that array's type here.
typedef struct {
    size_t offset;
    HirType *type;        // The type of the member or element
    HirExpr *value;
    int bit_width;        // Bit-fields: as in HirField, else 0
    int bit_offset;
} HirInitItem;

typedef enum {
    HIR_STMT_BLOCK,
    HIR_STMT_LOCAL_DECL,
    HIR_STMT_IF,
    HIR_STMT_WHILE,
    HIR_STMT_SWITCH,
    HIR_STMT_BREAK,
    HIR_STMT_CONTINUE,
    HIR_STMT_RETURN,
    HIR_STMT_EXPR,
    HIR_STMT_GOTO,
    HIR_STMT_LABEL
} HirStmtKind;

typedef struct {
    bool is_default;
    bool is_unlabeled;   // Statements before the first label: in scope in the arms, but never run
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
            bool is_decl_group;   // `int a, b;`: no scope of its own
        } block;

        struct {
            InternedStr name;
            uint32_t local_id;
            HirType *type;
            HirExpr *init;       // A single value, or NULL
            bool has_init_list;  // Zero-filled, then set from `items` in order
            HirInitItem *items;
            int item_count;
        } local_decl;

        struct {
            HirExpr *cond;
            struct HirStmt *then_branch;
            struct HirStmt *else_branch;
        } if_stmt;

        struct {
            HirExpr *cond;
            struct HirStmt *body;
            bool is_do;           // The body runs before the first test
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

        struct {
            InternedStr label;
            struct HirStmt *body;   // HIR_STMT_LABEL: the statement after it, or NULL
            struct HirExpr *target; // `goto *target;`, to one of the function's `label_addrs`
        } jump;                     // HIR_STMT_GOTO, HIR_STMT_LABEL
    };
} HirStmt;

typedef struct {
    InternedStr name;
    uint32_t local_id;
    HirType *type;
} HirParam;

typedef struct {
    InternedStr name;
    InternedStr link_name; // Its symbol: `name` unless `__asm__("...")` renamed it
    bool is_static;        // Internal linkage: no `.globl`
    HirType *return_type;
    HirParam *params;
    int param_count;
    bool is_variadic;     // Declared with a trailing `...`
    bool is_noreturn;     // Declared never to return
    bool has_volatile;    // `volatile` appears in its definition
    bool is_constructor, is_destructor;   // Runs before `main`, or after it returns
    bool is_weak;         // `weak`: `.weak` instead of `.globl`, also when it is only declared
    InternedStr section;  // `section("name")`, or NULL for `.text`
    int ctor_priority, dtor_priority;     // `constructor(N)`: lower runs first; -1 for none
    uint32_t local_count; // Total locals + params in function (for MIR slots)
    // The labels whose addresses `&&label` takes, with their assembly symbols: where `goto *p` may go
    InternedStr *label_addrs, *label_syms;
    int label_addr_count;
    HirStmt *body;
    Span span;
} HirFunction;

typedef enum {
    HIR_INIT_INT,      // Integer, `char` or pointer constant
    HIR_INIT_FLOAT,    // `float` / `double` constant
    HIR_INIT_STRING,   // `char *` pointing at a string literal
    HIR_INIT_CHARS,    // `char` array holding a string literal
    HIR_INIT_ADDR      // Address of a function or variable: symbol `str_val`, plus `int_val` bytes
} HirInitKind;

// A constant stored in a global before the program starts
typedef struct {
    HirInitKind kind;
    size_t offset;     // Where in the global
    HirType *type;
    long long int_val;
    double float_val;
    LongDouble ld_val;    // HIR_INIT_FLOAT of type `long double`
    InternedStr str_val;
    size_t str_len;
} HirConstInit;

typedef struct {
    InternedStr name;
    InternedStr link_name; // Its symbol: `name`, or `name.N` for a `static` local
    HirType *type;
    bool is_extern;       // Declared only (`extern int x;`): defined elsewhere
    bool has_initializer; // Defined with `= ...`; else zero, unless a later definition sets it
    bool is_static;       // Internal linkage: no `.globl`
    bool is_thread_local; // `__thread`/`_Thread_local`: in `.tdata` or `.tbss`, one copy per thread
    bool is_weak;         // `weak`: `.weak` instead of `.globl`, also when it is only declared
    InternedStr section;  // `section("name")`, or NULL for `.data` or `.bss`
    const char *section_flags;   // With `section`: the assembler's flags and type for it
    HirConstInit *inits;  // By offset, without overlaps; the bytes between them are zero
    int init_count;       // 0: all zero (`.bss`)
    Span span;
} HirGlobal;

// `alias("target")`: symbol `name` is another name for `target`, defined in the same file
typedef struct {
    InternedStr name, target;
    bool is_function;
    bool is_static;       // No `.globl`
    bool is_weak;
} HirAlias;

typedef struct {
    HirStructDef **structs;
    int struct_count;
    HirAlias *aliases;
    int alias_count;
    HirFunction **functions;
    int function_count;
    HirGlobal *globals;
    int global_count;
} HirModule;

// ============================================================================
// 3. TYPE CHECKER API
// ============================================================================

HirModule *typeck_lower_ast(const AstTranslationUnit *tu, Arena *hir_arena,
                            StringInterner *interner, DiagEngine *diag);
void hir_print(const HirModule *mod);

#endif // COMPILER_HIR_H
