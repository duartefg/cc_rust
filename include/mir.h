#ifndef COMPILER_MIR_H
#define COMPILER_MIR_H

#include "arena.h"
#include "hir.h"
#include "diag.h"
#include <stdbool.h>
#include <stdint.h>

// ============================================================================
// 1. MIR PLACES, OPERANDS & RVALUES (Three-Address Code)
// ============================================================================

typedef uint32_t MirLocalId;
typedef uint32_t MirBlockId;

typedef struct {
    MirLocalId local;
    bool deref;            // true if `(*local)`
    HirField *field;       // non-NULL if `.field` projection applied
} MirPlace;

typedef enum {
    MIR_OP_COPY,
    MIR_OP_CONST_INT,
    MIR_OP_CONST_FLOAT,
    MIR_OP_CONST_STR
} MirOperandKind;

typedef struct {
    MirOperandKind kind;
    HirType *type;
    size_t str_len;       // MIR_OP_CONST_STR
    union {
        MirPlace place;
        long long int_val;
        double float_val;
        LongDouble ld_val;    // MIR_OP_CONST_FLOAT of type `long double`
        InternedStr str_val;
    };
} MirOperand;

typedef enum {
    MIR_RV_USE,            // Direct operand copy/move
    MIR_RV_REF,            // &place (borrow / address-of)
    MIR_RV_UNARY,          // -op, !op
    MIR_RV_BINARY,         // lhs op rhs
    MIR_RV_CALL,           // func(args...)
    MIR_RV_CAST,           // Numeric conversion of `cast_from` to the destination's type
    MIR_RV_VA_START,       // Initialize the `va_list` that `va_ap` points to
    MIR_RV_VA_ARG,         // Fetch the next variadic argument (destination's type) from `va_ap`
    MIR_RV_GLOBAL_ADDR,    // Address of the global variable `global_name`
    MIR_RV_FUNC_ADDR,      // Address of the function whose symbol is `global_name`
    MIR_RV_ZERO            // All bytes zero, for the start of `T x = { ... }`
} MirRvalueKind;

typedef struct {
    MirRvalueKind kind;
    bool is_thread_local;   // MIR_RV_GLOBAL_ADDR: the variable has one copy per thread
    union {
        MirOperand use;
        MirOperand cast_from;
        MirOperand va_ap;      // Address of a `va_list` (array decays to its address)
        MirPlace ref_place;
        InternedStr global_name;
        struct {
            TokenType op;
            MirOperand operand;
        } unary;
        struct {
            TokenType op;
            MirOperand lhs;
            MirOperand rhs;
        } binary;
        struct {
            bool is_indirect;      // Call through the function pointer in local `callee`
            MirLocalId callee;
            InternedStr func_name; // "" when indirect
            InternedStr link_name; // The symbol to call; NULL means `func_name`
            MirOperand *args;
            int arg_count;
            int fixed_arg_count;   // With has_varargs, args from here on went through `...`
            bool has_varargs;
            bool is_noreturn;      // It never returns: declared so, or worked out from its body
            const HirType *result_type;
            uint64_t borrowed;     // Bit i: argument i is only borrowed, the caller still owns it
            const struct HirAsm *asm_info; // `__asm__` (see HirAsm); else NULL
            int atomic_op;         // A HirAtomicOp: codegen expands the built-in
            bool calls_back;       // A library function that may run code of the program that it
                                   // is not given, as `raise` runs a signal handler
            bool allocates;        // A function of the file that returns new memory, as `malloc`
                                   // does (see find_allocators)
        } call;
    };
} MirRvalue;

// ============================================================================
// 2. MIR STATEMENTS & BASIC BLOCK TERMINATORS
// ============================================================================

typedef enum {
    MIR_STMT_ASSIGN,       // place = rvalue
    MIR_STMT_STORAGE_DEAD  // Scope exit marker for local slot
} MirStmtKind;

typedef struct {
    MirStmtKind kind;
    Span span;
    union {
        struct {
            MirPlace lhs;
            MirRvalue rhs;
        } assign;
        MirLocalId dead_local;
    };
    // The statement stores a pointer computed from what these slots own (`g = p + 1`) where
    // it may outlive them, so they give up their memory. Set by find_given_up.
    const uint32_t *given_up;
    int given_up_count;
    // The statement turns an address in the memory of these slots into a number. They are not
    // freed automatically after it. Set by find_given_up.
    const uint32_t *numbered;
    int numbered_count;
} MirStmt;

typedef enum {
    MIR_TERM_NONE,
    MIR_TERM_GOTO,         // Unconditional jump -> target
    MIR_TERM_SWITCH_INT,   // If cond != 0 -> then_bb else -> else_bb
    MIR_TERM_RETURN        // Return from function
} MirTerminatorKind;

typedef struct {
    MirTerminatorKind kind;
    Span span;
    union {
        MirBlockId goto_target;
        struct {
            MirOperand cond;
            MirBlockId then_bb;
            MirBlockId else_bb;
            bool is_case;      // Tests one `case` of a `switch`: the block's last statement
                               // compares, and only `else_bb` goes on to the next one
            bool is_computed_goto;   // Tests one target of `goto *p`: the block's last statement
                                     // compares `p` with a label's address (see lower_computed_goto)
        } switch_int;
        MirOperand return_val; // Valid if has_return_val == true
    };
    bool has_return_val;
} MirTerminator;

typedef struct {
    MirBlockId id;
    MirStmt *stmts;
    int stmt_count;
    int stmt_cap;
    MirTerminator terminator;
} MirBasicBlock;

typedef struct {
    InternedStr name;
    HirType *type;
    bool is_param;
    bool is_temp;
    bool is_borrow;   // Temp holding a pointer only to dereference it (`*s.p`): never owns
    InternedStr global; // Temp holding the address of the global with this symbol, else NULL
    Span span;
} MirLocalDecl;

typedef struct {
    InternedStr name;
    InternedStr link_name;   // Its symbol: `name` unless `__asm__` renamed it
    bool is_static;          // Internal linkage: no `.globl`
    HirType *return_type;
    int param_count;
    bool is_variadic;
    bool is_noreturn;     // Declared never to return
    bool has_volatile;    // `volatile` appears in it: its named locals stay in memory
    bool is_constructor, is_destructor;   // Runs before `main`, or after it returns
    bool is_weak;         // `weak`: `.weak` instead of `.globl`, also when it is only declared
    InternedStr section;  // `section("name")`, or NULL for `.text`
    int ctor_priority, dtor_priority;     // `constructor(N)`: lower runs first; -1 for none

    MirLocalDecl *locals;
    uint32_t local_count;
    uint32_t local_cap;

    MirBasicBlock *blocks;
    uint32_t block_count;
    uint32_t block_cap;
    Span span;

    // The labels whose addresses `&&label` takes: their assembly symbols, and their blocks
    InternedStr *label_syms;
    MirBlockId *label_blocks;
    int label_addr_count;
} MirBody;

typedef struct {
    MirBody **bodies;
    int body_count;
    const HirGlobal *globals;   // Emitted as `.data` / `.bss` by the code generator
    int global_count;
    const HirAlias *aliases;
    int alias_count;
    struct ResultFlows *flows;   // What functions do with their pointer parameters
} MirModule;

// ============================================================================
// 3. MIR LOWERING & BORROW / OWNERSHIP SAFETY CHECKER API
// ============================================================================

MirModule *mir_lower_hir(const HirModule *hir, Arena *mir_arena,
                         StringInterner *interner, DiagEngine *diag);
void mir_elaborate_drops(MirModule *mir, Arena *mir_arena,
                         StringInterner *interner);
// Works out what each function does with its pointer parameters, for all the files to be
// checked together: a call to a function of another of them uses what it does. Run after
// lowering, also without the checks.
void mir_infer_flows(MirModule *const *mods, int mod_count, Arena *arena);
// The safety checks, of files checked together
void mir_check_safety(MirModule *const *mods, int mod_count, DiagEngine *diag);
// ".inner.x": the path inside struct `ty` to the field of type `want` at byte offset `off`
bool mir_field_path(const HirType *ty, size_t off, const HirType *want, char *buf, size_t cap);
void mir_print(const MirModule *mir);

// Reports uses of memory freed through a member of a struct behind a pointer (freed.c)
void mir_check_freed_members(const MirModule *mir, DiagEngine *diag);
// Whether `call` is of a library function that neither frees memory nor stores pointers in it
bool mir_is_harmless_libc(const MirRvalue *call);

// ============================================================================
// 4. AFTER THE CHECKS (opt.c)
// ============================================================================

typedef enum {
    MIR_USE_READ,              // Its value, or a field of it
    MIR_USE_POINTER,           // Its value, to go through it: `*p`
    MIR_USE_POINTER_TO_STORE,  // The same, to store what the statement calculates
    MIR_USE_SET,               // All of it is set
    MIR_USE_MEMORY             // Its address, or a part of it is set
} MirUseKind;

typedef struct {
    MirLocalId local;
    MirUseKind kind;
} MirUse;

// The locals that a statement or terminator uses, one at a time, what it sets last:
//     MirUses it = mir_stmt_uses(st);
//     for (MirUse u; mir_next_use(&it, &u);) ...
typedef struct {
    const MirStmt *stmt;         // Or NULL, for `term`
    const MirTerminator *term;
    int next;                    // The position to look at next
} MirUses;

MirUses mir_stmt_uses(const MirStmt *st);
MirUses mir_terminator_uses(const MirTerminator *term);
bool mir_next_use(MirUses *it, MirUse *out);

// Calculates constant expressions, and leaves out values that nothing uses
void mir_optimize(MirModule *mir);

#endif // COMPILER_MIR_H
