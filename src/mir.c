#include "mir.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// 1. CFG BUILDER HELPERS
// ============================================================================

// For programs that declare these themselves
static bool is_noreturn_func(const char *name) {
    return strcmp(name, "exit") == 0 || strcmp(name, "abort") == 0 ||
           strcmp(name, "_Exit") == 0;
}

typedef struct {
    MirBlockId break_bb;
    MirBlockId continue_bb;   // UINT32_MAX when inside a `switch` (so `continue` targets enclosing loop!)
    int active_local_depth;   // Active locals count upon entering loop/switch
} ControlTarget;

typedef struct {
    Arena *arena;
    StringInterner *interner;
    MirBody *body;
    MirBlockId current_bb;
    MirLocalId *active_locals;   // Locals in scope, innermost last (grows in the arena)
    int active_local_count;
    int active_local_cap;
    ControlTarget *ctrl_stack;   // Enclosing loops / switches, innermost at `ctrl_top`
    int ctrl_top;
    int ctrl_cap;
    ArenaVec labels;             // JumpPoint, each label of the function used so far
    ArenaVec gotos;              // JumpPoint
    const HirFunction *fn;
    ArenaVec computed_gotos;     // JumpPoint, each `goto *p` (with no label)
    MirLocalId computed_target;  // The local that each `goto *p` sets to `p`
    bool has_computed_target;
    HirType *wide_types[3];      // `unsigned long`, `long` and `int`, for the halves of an `__int128`
    HirField *wide_fields[3];    // Its low half, and its high half as unsigned or signed
} MirBuilder;

// Where a `goto` or label is: the locals in scope there tell which ones a jump leaves
typedef struct {
    InternedStr label;
    MirBlockId bb;               // The label's block, or the one that ends in the `goto`
    Span span;
    const MirLocalId *active;
    int active_count;
} JumpPoint;

static void push_active_local(MirBuilder *b, MirLocalId id) {
    if (b->active_local_count == b->active_local_cap) {
        int cap = b->active_local_cap ? b->active_local_cap * 2 : 32;
        MirLocalId *grown = ARENA_ARRAY(b->arena, MirLocalId, (size_t)cap);
        if (b->active_local_count > 0) {
            memcpy(grown, b->active_locals, sizeof(MirLocalId) * (size_t)b->active_local_count);
        }
        b->active_locals = grown;
        b->active_local_cap = cap;
    }
    b->active_locals[b->active_local_count++] = id;
}

static void push_ctrl(MirBuilder *b, ControlTarget target) {
    if (b->ctrl_top + 1 == b->ctrl_cap) {
        int cap = b->ctrl_cap ? b->ctrl_cap * 2 : 16;
        ControlTarget *grown = ARENA_ARRAY(b->arena, ControlTarget, (size_t)cap);
        if (b->ctrl_top >= 0) {
            memcpy(grown, b->ctrl_stack, sizeof(ControlTarget) * (size_t)(b->ctrl_top + 1));
        }
        b->ctrl_stack = grown;
        b->ctrl_cap = cap;
    }
    b->ctrl_stack[++b->ctrl_top] = target;
}

static MirLocalId mir_new_temp(MirBuilder *b, HirType *type, Span span) {
    MirBody *body = b->body;
    if (body->local_count >= body->local_cap) {
        uint32_t new_cap = body->local_cap * 2;
        MirLocalDecl *next = ARENA_ARRAY(b->arena, MirLocalDecl, new_cap);
        memcpy(next, body->locals, sizeof(MirLocalDecl) * body->local_count);
        body->locals = next;
        body->local_cap = new_cap;
    }
    MirLocalId id = body->local_count++;
    char buf[32];
    snprintf(buf, sizeof(buf), "_t%u", id);
    body->locals[id] = (MirLocalDecl){
        .name = intern_cstr(b->interner, buf),
        .type = type,
        .is_param = false,
        .is_temp = true,
        .span = span
    };
    return id;
}

static MirBlockId mir_new_block(MirBuilder *b) {
    MirBody *body = b->body;
    if (body->block_count >= body->block_cap) {
        uint32_t new_cap = body->block_cap * 2;
        MirBasicBlock *next = ARENA_ARRAY(b->arena, MirBasicBlock, new_cap);
        memcpy(next, body->blocks, sizeof(MirBasicBlock) * body->block_count);
        body->blocks = next;
        body->block_cap = new_cap;
    }
    MirBlockId id = body->block_count++;
    MirBasicBlock *bb = &body->blocks[id];
    memset(bb, 0, sizeof(MirBasicBlock));
    bb->id = id;
    bb->stmt_cap = 16;
    bb->stmts = ARENA_ARRAY(b->arena, MirStmt, 16);
    return id;
}

static void mir_push_stmt(MirBuilder *b, MirStmt stmt) {
    MirBasicBlock *bb = &b->body->blocks[b->current_bb];
    if (bb->terminator.kind != MIR_TERM_NONE) return; // Dead code after terminator
    if (bb->stmt_count >= bb->stmt_cap) {
        int new_cap = bb->stmt_cap * 2;
        MirStmt *next = ARENA_ARRAY(b->arena, MirStmt, (size_t)new_cap);
        memcpy(next, bb->stmts, sizeof(MirStmt) * (size_t)bb->stmt_count);
        bb->stmts = next;
        bb->stmt_cap = new_cap;
    }
    bb->stmts[bb->stmt_count++] = stmt;
}

static void mir_terminate(MirBuilder *b, MirTerminator term) {
    MirBasicBlock *bb = &b->body->blocks[b->current_bb];
    if (bb->terminator.kind == MIR_TERM_NONE) {
        bb->terminator = term;
    }
}

static bool mir_block_terminated(const MirBuilder *b, MirBlockId id) {
    return b->body->blocks[id].terminator.kind != MIR_TERM_NONE;
}

// ============================================================================
// 2. HIR -> MIR LOWERING (Places, Operands, Statements & Control Flow)
// ============================================================================

// Ends the scope of the locals declared since there were `count`, last one first
static void end_scope(MirBuilder *b, int count, Span span) {
    for (int i = b->active_local_count - 1; i >= count; i--) {
        mir_push_stmt(b, (MirStmt){ .kind = MIR_STMT_STORAGE_DEAD, .span = span, .dead_local = b->active_locals[i] });
    }
    b->active_local_count = count;
}

static MirOperand lower_expr_to_operand(MirBuilder *b, const HirExpr *expr);
static void lower_stmt(MirBuilder *b, const HirStmt *stmt);
static void lower_cond(MirBuilder *b, const HirExpr *cond, MirBlockId then_bb,
                       MirBlockId else_bb, Span span);

// Lowers a pointer that is about to be dereferenced or called to a local that holds it
// Whether a place reached through a pointer of type `a` has the type it has through `b`
static bool same_pointee(const HirType *a, const HirType *b) {
    if (a == b) return true;
    if (a->kind != HIR_TY_POINTER || b->kind != HIR_TY_POINTER) return false;
    const HirType *x = a->pointee, *y = b->pointee;
    if (x == y) return true;
    if (x->kind != y->kind || x->size != y->size) return false;
    if (x->kind == HIR_TY_STRUCT) return x->struct_def == y->struct_def;
    if (x->kind == HIR_TY_ARRAY) return x->array.elem->kind == y->array.elem->kind &&
                                        x->array.elem->size == y->array.elem->size;
    return x->kind != HIR_TY_FUNC && x->kind != HIR_TY_VECTOR;
}

static MirLocalId lower_pointer_to_local(MirBuilder *b, const HirExpr *ptr) {
    MirOperand op = lower_expr_to_operand(b, ptr);
    HirType *ty = ptr->type;
    if (ty->kind == HIR_TY_ARRAY) {   // `*arr`, `arr->x`: copying an array gives its address
        ty = ARENA_NEW(b->arena, HirType);
        ty->kind = HIR_TY_POINTER;
        ty->size = ty->align = 8;
        ty->pointee = ptr->type->array.elem;
    } else if (op.kind == MIR_OP_COPY && !op.place.deref && !op.place.field &&
               same_pointee(b->body->locals[op.place.local].type, ty)) {
        // Not for `*(u16 *)p` with `char *p`: `(*p)` would be one byte
        return op.place.local;
    }
    // `*s.p` / `**pp`: copy the pointer into a borrow temp, which reads it without moving it
    MirLocalId tmp = mir_new_temp(b, ty, ptr->span);
    b->body->locals[tmp].is_borrow = true;
    mir_push_stmt(b, (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = ptr->span,
        .assign = { .lhs = { .local = tmp }, .rhs = { .kind = MIR_RV_USE, .use = op } }
    });
    return tmp;
}

static MirPlace lower_lvalue_to_place(MirBuilder *b, const HirExpr *expr) {
    if (expr->kind == HIR_EXPR_VAR && expr->var.is_global) {
        // A global lives outside the frame: take its address into a temp and go through
        // `(*temp)`, so fields, arrays and the safety checks work as for any pointer
        HirType *ptr_ty = ARENA_NEW(b->arena, HirType);
        ptr_ty->kind = HIR_TY_POINTER;
        ptr_ty->size = 8;
        ptr_ty->align = 8;
        ptr_ty->pointee = expr->type;
        MirLocalId tmp = mir_new_temp(b, ptr_ty, expr->span);
        b->body->locals[tmp].global = expr->var.link_name;
        mir_push_stmt(b, (MirStmt){
            .kind = MIR_STMT_ASSIGN,
            .span = expr->span,
            .assign = {
                .lhs = { .local = tmp },
                .rhs = { .kind = MIR_RV_GLOBAL_ADDR, .is_thread_local = expr->var.is_thread_local,
                         .global_name = expr->var.link_name }
            }
        });
        return (MirPlace){ .local = tmp, .deref = true, .field = NULL };
    }
    if (expr->kind == HIR_EXPR_VAR) {
        return (MirPlace){ .local = expr->var.local_id, .deref = false, .field = NULL };
    }
    if (expr->kind == HIR_EXPR_DEREF && expr->unary.operand->kind == HIR_EXPR_ADDR_OF) {
        return lower_lvalue_to_place(b, expr->unary.operand->unary.operand);   // `(&x)->n` is `x.n`
    }
    if (expr->kind == HIR_EXPR_DEREF) {
        return (MirPlace){ .local = lower_pointer_to_local(b, expr->unary.operand), .deref = true };
    }
    if (expr->kind == HIR_EXPR_FIELD) {
        MirPlace base = lower_lvalue_to_place(b, expr->field.base);
        if (base.field) {
            // Nested `a.b.c`: a place holds one projection, so fold the offsets together
            HirField *combined = ARENA_NEW(b->arena, HirField);
            *combined = *expr->field.field;
            combined->offset += base.field->offset;
            base.field = combined;
        } else {
            base.field = expr->field.field;
        }
        return base;
    }
    // Fallback for rvalue expressions
    MirOperand op = lower_expr_to_operand(b, expr);
    if (op.kind == MIR_OP_COPY) return op.place;
    MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
    MirPlace lhs = { .local = tmp };
    mir_push_stmt(b, (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = expr->span,
        .assign = { .lhs = lhs, .rhs = { .kind = MIR_RV_USE, .use = op } }
    });
    return lhs;
}

// Whether argument `a` takes ownership of the heap pointer passed in it. Arguments passed
// through `...` (e.g. `printf("%p", p)`) are borrows, and so are those that
// mir_infer_flows found.
static bool arg_takes_ownership(const MirRvalue *rhs, int a) {
    if (rhs->call.has_varargs && a >= rhs->call.fixed_arg_count) return false;
    return a >= 64 || !(rhs->call.borrowed >> a & 1);
}

// The value of assignment `expr`, which is in `target` now. A number is copied out, since
// something else may change `target` before the value is used: `++i * f()`. So is the
// pointer of `p++` or `++p`, but it is only borrowed: `p` stays in charge.
static MirOperand copy_assigned_value(MirBuilder *b, const HirExpr *expr, MirPlace target) {
    MirOperand value = { .kind = MIR_OP_COPY, .type = expr->type, .place = target };
    bool is_number = hir_is_integer(expr->type) || expr->type->kind == HIR_TY_INT128 || expr->type->kind == HIR_TY_FLOAT ||
                     expr->type->kind == HIR_TY_DOUBLE || expr->type->kind == HIR_TY_LONG_DOUBLE;
    if (expr->assign.is_unused || !(is_number || expr->assign.is_step)) return value;
    MirLocalId copy = mir_new_temp(b, expr->type, expr->span);
    b->body->locals[copy].is_borrow = !is_number;
    mir_push_stmt(b, (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = expr->span,
        .assign = { .lhs = { .local = copy }, .rhs = { .kind = MIR_RV_USE, .use = value } }
    });
    value.place = (MirPlace){ .local = copy };
    return value;
}

// ---- Complex numbers ----
// A `T _Complex` is a struct of two `T`s. Its arithmetic becomes arithmetic on the parts;
// multiplying two complex numbers, or dividing by one, calls libgcc's __mulsc3/__muldc3 or
// __divsc3/__divdc3, as gcc does, for the results it gives with infinities and NaNs.

static bool is_complex(const HirType *t) {
    return t && t->kind == HIR_TY_STRUCT && t->struct_def && t->struct_def->is_complex;
}

static HirType *complex_part_type(const HirType *t) {
    return t->struct_def->fields[0].type;
}

// A new temporary set to `rv`
static MirOperand new_value(MirBuilder *b, HirType *ty, MirRvalue rv, Span span) {
    MirPlace p = { .local = mir_new_temp(b, ty, span) };
    mir_push_stmt(b, (MirStmt){ .kind = MIR_STMT_ASSIGN, .span = span, .assign = { .lhs = p, .rhs = rv } });
    return (MirOperand){ .kind = MIR_OP_COPY, .type = ty, .place = p };
}

// Part `k` of complex value `op`: 0 the real one, 1 the imaginary one
static MirOperand complex_part(MirBuilder *b, MirOperand op, int k, Span span) {
    if (op.kind != MIR_OP_COPY) op = new_value(b, op.type, (MirRvalue){ .kind = MIR_RV_USE, .use = op }, span);
    HirField *f = &op.type->struct_def->fields[k];
    MirPlace p = op.place;
    if (p.field) {
        HirField *combined = ARENA_NEW(b->arena, HirField);
        *combined = *f;
        combined->offset += p.field->offset;
        p.field = combined;
    } else {
        p.field = f;
    }
    return (MirOperand){ .kind = MIR_OP_COPY, .type = f->type, .place = p };
}

static MirOperand make_complex(MirBuilder *b, HirType *ty, MirOperand re, MirOperand im, Span span) {
    MirOperand whole = { .kind = MIR_OP_COPY, .type = ty, .place = { .local = mir_new_temp(b, ty, span) } };
    MirOperand parts[2] = { re, im };
    for (int k = 0; k < 2; k++) {
        mir_push_stmt(b, (MirStmt){
            .kind = MIR_STMT_ASSIGN,
            .span = span,
            .assign = { .lhs = complex_part(b, whole, k, span).place, .rhs = { .kind = MIR_RV_USE, .use = parts[k] } }
        });
    }
    return whole;
}

static MirOperand scalar_op(MirBuilder *b, TokenType op, MirOperand x, MirOperand y, HirType *ty, Span span) {
    return new_value(b, ty, (MirRvalue){ .kind = MIR_RV_BINARY, .binary = { .op = op, .lhs = x, .rhs = y } }, span);
}

static MirOperand negate(MirBuilder *b, MirOperand x, Span span) {
    return new_value(b, x.type, (MirRvalue){ .kind = MIR_RV_UNARY, .unary = { .op = TOKEN_MINUS, .operand = x } }, span);
}

// ---- 128-bit integers ----
// An `__int128` is 16 bytes in memory, the low half first, and is copied and passed as a
// struct of two `unsigned long`s would be, which is how the ABI passes it. Arithmetic is
// on the halves; multiplication, division, shifts and conversions to and from floating
// point call libgcc's helpers, as gcc does.

static bool is_wide(const HirType *t) {
    return t && t->kind == HIR_TY_INT128;
}

static HirType *wide_type(MirBuilder *b, int k) {   // 0: `unsigned long`, 1: `long`, 2: `int`
    if (!b->wide_types[k]) {
        HirType *t = ARENA_NEW(b->arena, HirType);
        t->kind = k == 2 ? HIR_TY_INT : HIR_TY_LONG;
        t->size = t->align = k == 2 ? 4 : 8;
        t->is_unsigned = k == 0;
        b->wide_types[k] = t;
    }
    return b->wide_types[k];
}

// Half `k` of `v`: the low one (0), always unsigned, or the high one (1), seen as signed
// when `is_signed`
static MirOperand wide_half(MirBuilder *b, MirOperand v, int k, bool is_signed, Span span) {
    HirType *ty = wide_type(b, k == 1 && is_signed ? 1 : 0);
    if (v.kind == MIR_OP_CONST_INT) {
        // A constant is a 64-bit value of the type it was converted from: here, signed
        long long half = k == 0 ? v.int_val : v.int_val < 0 && !v.type->is_unsigned ? -1 : 0;
        return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = ty, .int_val = half };
    }
    if (v.kind != MIR_OP_COPY) v = new_value(b, v.type, (MirRvalue){ .kind = MIR_RV_USE, .use = v }, span);
    int f = k == 0 ? 0 : is_signed ? 2 : 1;
    if (!b->wide_fields[f]) {
        HirField *field = ARENA_NEW(b->arena, HirField);
        field->name = k == 0 ? "lo" : "hi";
        field->type = ty;
        field->offset = k == 0 ? 0 : 8;
        b->wide_fields[f] = field;
    }
    MirPlace p = v.place;
    if (p.field) {
        HirField *combined = ARENA_NEW(b->arena, HirField);
        *combined = *b->wide_fields[f];
        combined->offset += p.field->offset;
        p.field = combined;
    } else {
        p.field = b->wide_fields[f];
    }
    return (MirOperand){ .kind = MIR_OP_COPY, .type = ty, .place = p };
}

static MirOperand make_wide(MirBuilder *b, HirType *ty, MirOperand lo, MirOperand hi, Span span) {
    MirOperand whole = { .kind = MIR_OP_COPY, .type = ty, .place = { .local = mir_new_temp(b, ty, span) } };
    MirOperand parts[2] = { lo, hi };
    for (int k = 0; k < 2; k++) {
        mir_push_stmt(b, (MirStmt){
            .kind = MIR_STMT_ASSIGN,
            .span = span,
            .assign = { .lhs = wide_half(b, whole, k, false, span).place,
                        .rhs = { .kind = MIR_RV_USE, .use = parts[k] } }
        });
    }
    return whole;
}

static MirOperand half_op(MirBuilder *b, TokenType op, MirOperand x, MirOperand y, HirType *ty, Span span) {
    return new_value(b, ty, (MirRvalue){ .kind = MIR_RV_BINARY, .binary = { .op = op, .lhs = x, .rhs = y } }, span);
}

static MirOperand half_cast(MirBuilder *b, MirOperand v, HirType *to, Span span) {
    if (v.kind == MIR_OP_CONST_INT && hir_is_integer(to)) {
        v.type = to;
        return v;
    }
    return new_value(b, to, (MirRvalue){ .kind = MIR_RV_CAST, .cast_from = v }, span);
}

// A call of libgcc's `name`, which returns a `ret`
static MirOperand wide_libcall(MirBuilder *b, const char *name, HirType *ret, MirOperand *args, int n, Span span) {
    MirOperand *copy = ARENA_ARRAY(b->arena, MirOperand, (size_t)n);
    memcpy(copy, args, (size_t)n * sizeof(MirOperand));
    return new_value(b, ret, (MirRvalue){
        .kind = MIR_RV_CALL,
        .call = { .func_name = intern_cstr(b->interner, name), .args = copy, .arg_count = n,
                  .fixed_arg_count = n, .result_type = ret }
    }, span);
}

static MirOperand convert_value(MirBuilder *b, MirOperand v, HirType *to, Span span);

// Converts `v` to or from an `__int128`
static MirOperand convert_wide(MirBuilder *b, MirOperand v, HirType *to, Span span) {
    bool from_wide = is_wide(v.type), to_wide = is_wide(to);
    bool is_fp = to->kind == HIR_TY_FLOAT || to->kind == HIR_TY_DOUBLE || to->kind == HIR_TY_LONG_DOUBLE ||
                 v.type->kind == HIR_TY_FLOAT || v.type->kind == HIR_TY_DOUBLE || v.type->kind == HIR_TY_LONG_DOUBLE;
    if (from_wide && to_wide) {
        if (v.type->is_unsigned == to->is_unsigned) return v;
        return make_wide(b, to, wide_half(b, v, 0, false, span), wide_half(b, v, 1, false, span), span);
    }
    if (is_fp) {
        // `__floattidf`, `__floatuntisf`, `__fixdfti`, `__fixunssfti`, `__fixxfti`, ...
        const HirType *fp = from_wide ? to : v.type, *wide = from_wide ? v.type : to;
        char name[24];
        snprintf(name, sizeof(name), from_wide ? "__float%sti%cf" : "__fix%s%cfti",
                 !wide->is_unsigned ? "" : from_wide ? "un" : "uns",
                 fp->kind == HIR_TY_FLOAT ? 's' : fp->kind == HIR_TY_DOUBLE ? 'd' : 'x');
        return wide_libcall(b, name, to, &v, 1, span);
    }
    if (from_wide) {
        MirOperand lo = wide_half(b, v, 0, false, span);
        if (to->kind == HIR_TY_BOOL) {
            MirOperand any = half_op(b, TOKEN_PIPE, lo, wide_half(b, v, 1, false, span), wide_type(b, 0), span);
            return convert_value(b, any, to, span);
        }
        return convert_value(b, lo, to, span);
    }
    // A narrower integer: its value, extended by its sign or by zeros
    if (v.kind == MIR_OP_CONST_INT) {
        MirOperand c = v;
        if (v.type->is_unsigned && v.type->size < 8) c.int_val = (long long)((unsigned long long)v.int_val & ((1ULL << (8 * v.type->size)) - 1));
        long long hi = !v.type->is_unsigned && v.int_val < 0 ? -1 : 0;
        return make_wide(b, to, (MirOperand){ .kind = MIR_OP_CONST_INT, .type = wide_type(b, 0), .int_val = c.int_val },
                         (MirOperand){ .kind = MIR_OP_CONST_INT, .type = wide_type(b, 0), .int_val = hi }, span);
    }
    bool is_signed = !v.type->is_unsigned && v.type->kind != HIR_TY_BOOL && v.type->kind != HIR_TY_POINTER;
    MirOperand lo = half_cast(b, v, wide_type(b, is_signed ? 1 : 0), span);
    MirOperand hi = is_signed
        ? half_op(b, TOKEN_RSHIFT, lo, (MirOperand){ .kind = MIR_OP_CONST_INT, .type = wide_type(b, 2), .int_val = 63 },
                  wide_type(b, 1), span)
        : (MirOperand){ .kind = MIR_OP_CONST_INT, .type = wide_type(b, 0), .int_val = 0 };
    return make_wide(b, to, half_cast(b, lo, wide_type(b, 0), span), half_cast(b, hi, wide_type(b, 0), span), span);
}

// `x op y` where `x` or `y` is an `__int128`: of type `ty`, the `__int128` both have, or
// `int` for a comparison. For a shift, `y` is the count.
static MirOperand lower_wide_binary(MirBuilder *b, TokenType op, MirOperand x, MirOperand y, HirType *ty, Span span) {
    HirType *u64 = wide_type(b, 0), *i64 = wide_type(b, 1);
    if (op == TOKEN_LSHIFT || op == TOKEN_RSHIFT) {
        MirOperand count = is_wide(y.type) ? wide_half(b, y, 0, false, span) : convert_value(b, y, i64, span);
        if (!is_wide(x.type)) {   // `n << w`: only the count is an `__int128`
            return half_op(b, op, x, half_cast(b, count, x.type->size > 4 ? x.type : wide_type(b, 2), span), ty, span);
        }
        const char *name = op == TOKEN_LSHIFT ? "__ashlti3" : x.type->is_unsigned ? "__lshrti3" : "__ashrti3";
        MirOperand args[2] = { x, half_cast(b, count, i64, span) };
        return wide_libcall(b, name, x.type, args, 2, span);
    }
    HirType *w = is_wide(x.type) ? x.type : y.type;
    if (!is_wide(x.type)) x = convert_value(b, x, w, span);
    if (!is_wide(y.type)) y = convert_value(b, y, w, span);
    MirOperand xl = wide_half(b, x, 0, false, span), yl = wide_half(b, y, 0, false, span);
    MirOperand xh = wide_half(b, x, 1, false, span), yh = wide_half(b, y, 1, false, span);
    HirType *int_ty = wide_type(b, 2);
    switch (op) {
        case TOKEN_PLUS: {
            MirOperand lo = half_op(b, TOKEN_PLUS, xl, yl, u64, span);
            MirOperand carry = half_cast(b, half_op(b, TOKEN_LT, lo, xl, int_ty, span), u64, span);
            MirOperand hi = half_op(b, TOKEN_PLUS, half_op(b, TOKEN_PLUS, xh, yh, u64, span), carry, u64, span);
            return make_wide(b, w, lo, hi, span);
        }
        case TOKEN_MINUS: {
            MirOperand lo = half_op(b, TOKEN_MINUS, xl, yl, u64, span);
            MirOperand borrow = half_cast(b, half_op(b, TOKEN_LT, xl, yl, int_ty, span), u64, span);
            MirOperand hi = half_op(b, TOKEN_MINUS, half_op(b, TOKEN_MINUS, xh, yh, u64, span), borrow, u64, span);
            return make_wide(b, w, lo, hi, span);
        }
        case TOKEN_AMPERSAND:
        case TOKEN_PIPE:
        case TOKEN_CARET:
            return make_wide(b, w, half_op(b, op, xl, yl, u64, span), half_op(b, op, xh, yh, u64, span), span);
        case TOKEN_STAR:
        case TOKEN_SLASH:
        case TOKEN_PERCENT: {
            const char *name = op == TOKEN_STAR ? "__multi3"
                             : op == TOKEN_SLASH ? (w->is_unsigned ? "__udivti3" : "__divti3")
                             : (w->is_unsigned ? "__umodti3" : "__modti3");
            MirOperand args[2] = { x, y };
            return wide_libcall(b, name, w, args, 2, span);
        }
        case TOKEN_EQUAL_EQUAL:
        case TOKEN_BANG_EQUAL: {
            MirOperand diff = half_op(b, TOKEN_PIPE, half_op(b, TOKEN_CARET, xl, yl, u64, span),
                                      half_op(b, TOKEN_CARET, xh, yh, u64, span), u64, span);
            return half_op(b, op, diff, (MirOperand){ .kind = MIR_OP_CONST_INT, .type = u64, .int_val = 0 }, ty, span);
        }
        default: {   // `<`, `<=`, `>`, `>=`: the high halves decide, unless they are equal
            bool is_signed = !w->is_unsigned;
            MirOperand sxh = wide_half(b, x, 1, is_signed, span), syh = wide_half(b, y, 1, is_signed, span);
            TokenType strict = op == TOKEN_LT || op == TOKEN_LT_EQUAL ? TOKEN_LT : TOKEN_GT;
            MirOperand high = half_op(b, strict, sxh, syh, int_ty, span);
            MirOperand same = half_op(b, TOKEN_EQUAL_EQUAL, xh, yh, int_ty, span);
            MirOperand low = half_op(b, op, xl, yl, int_ty, span);
            MirOperand r = half_op(b, TOKEN_PIPE, high, half_op(b, TOKEN_AMPERSAND, same, low, int_ty, span), int_ty, span);
            return convert_value(b, r, ty, span);
        }
    }
}

static MirOperand lower_wide_unary(MirBuilder *b, TokenType op, MirOperand x, HirType *ty, Span span) {
    if (op == TOKEN_MINUS) {
        MirOperand zero = { .kind = MIR_OP_CONST_INT, .type = wide_type(b, 2), .int_val = 0 };
        return lower_wide_binary(b, TOKEN_MINUS, zero, x, ty, span);
    }
    if (op == TOKEN_TILDE) {
        HirType *u64 = wide_type(b, 0);
        MirOperand halves[2];
        for (int k = 0; k < 2; k++) {
            halves[k] = new_value(b, u64, (MirRvalue){ .kind = MIR_RV_UNARY,
                                                       .unary = { .op = TOKEN_TILDE, .operand = wide_half(b, x, k, false, span) } },
                                  span);
        }
        return make_wide(b, ty, halves[0], halves[1], span);
    }
    return convert_value(b, x, ty, span);   // `+x`
}

// Converts `v` between numeric types, complex ones too
static MirOperand convert_value(MirBuilder *b, MirOperand v, HirType *to, Span span) {
    bool from_complex = is_complex(v.type), to_complex = is_complex(to);
    if (from_complex && to_complex) {
        if (v.type->struct_def == to->struct_def) return v;
        HirType *part = complex_part_type(to);
        return make_complex(b, to, convert_value(b, complex_part(b, v, 0, span), part, span),
                            convert_value(b, complex_part(b, v, 1, span), part, span), span);
    }
    if (from_complex) return convert_value(b, complex_part(b, v, 0, span), to, span);
    if (to_complex) {
        HirType *part = complex_part_type(to);
        MirOperand zero = { .kind = MIR_OP_CONST_FLOAT, .type = part, .float_val = 0.0 };
        return make_complex(b, to, convert_value(b, v, part, span), zero, span);
    }
    if (is_wide(v.type) || is_wide(to)) return convert_wide(b, v, to, span);
    if (v.type->kind == to->kind && v.type->is_unsigned == to->is_unsigned) return v;
    if (v.kind == MIR_OP_CONST_INT && to->kind == HIR_TY_LONG_DOUBLE) {
        long double f = v.type->is_unsigned ? (long double)(unsigned long long)v.int_val : (long double)v.int_val;
        return (MirOperand){ .kind = MIR_OP_CONST_FLOAT, .type = to, .ld_val = ld_make(f) };
    }
    if (v.kind == MIR_OP_CONST_INT && (to->kind == HIR_TY_FLOAT || to->kind == HIR_TY_DOUBLE)) {
        double f = v.type->is_unsigned ? (double)(unsigned long long)v.int_val : (double)v.int_val;
        return (MirOperand){ .kind = MIR_OP_CONST_FLOAT, .type = to, .float_val = to->kind == HIR_TY_FLOAT ? (float)f : f };
    }
    return new_value(b, to, (MirRvalue){ .kind = MIR_RV_CAST, .cast_from = v }, span);
}

// `__muldc3(a, b, c, d)` and the like: (a + bi) op (c + di), in libgcc
static MirOperand complex_libcall(MirBuilder *b, const char *op, HirType *ty, MirOperand *parts, Span span) {
    char name[16];
    snprintf(name, sizeof(name), "__%s%cc3", op, complex_part_type(ty)->kind == HIR_TY_FLOAT ? 's' : 'd');
    MirOperand *args = ARENA_ARRAY(b->arena, MirOperand, 4);
    memcpy(args, parts, 4 * sizeof(MirOperand));
    return new_value(b, ty, (MirRvalue){
        .kind = MIR_RV_CALL,
        .call = { .func_name = intern_cstr(b->interner, name), .args = args, .arg_count = 4,
                  .fixed_arg_count = 4, .result_type = ty }
    }, span);
}

// `x op y`, where at least one is complex, of type `ty`, and a real one has the type of
// the parts. The result has type `ty`: complex, or `int` for `==` and `!=`.
static MirOperand lower_complex_binary(MirBuilder *b, TokenType op, MirOperand x, MirOperand y, HirType *ty,
                                       Span span) {
    HirType *c = is_complex(x.type) ? x.type : y.type, *part = complex_part_type(c);
    bool xc = is_complex(x.type), yc = is_complex(y.type);
    MirOperand zero = { .kind = MIR_OP_CONST_FLOAT, .type = part, .float_val = 0.0 };
    MirOperand xr = xc ? complex_part(b, x, 0, span) : x, xi = xc ? complex_part(b, x, 1, span) : zero;
    MirOperand yr = yc ? complex_part(b, y, 0, span) : y, yi = yc ? complex_part(b, y, 1, span) : zero;
    switch (op) {
        case TOKEN_PLUS:
        case TOKEN_MINUS: {
            MirOperand im = xc && yc ? scalar_op(b, op, xi, yi, part, span)
                          : xc ? xi : op == TOKEN_PLUS ? yi : negate(b, yi, span);
            return make_complex(b, c, scalar_op(b, op, xr, yr, part, span), im, span);
        }
        case TOKEN_STAR:
            if (xc && yc) return complex_libcall(b, "mul", c, (MirOperand[]){ xr, xi, yr, yi }, span);
            return make_complex(b, c, scalar_op(b, op, xr, yr, part, span),
                                scalar_op(b, op, xc ? xi : xr, yc ? yi : yr, part, span), span);
        case TOKEN_SLASH:
            if (yc) return complex_libcall(b, "div", c, (MirOperand[]){ xr, xi, yr, yi }, span);
            return make_complex(b, c, scalar_op(b, op, xr, yr, part, span), scalar_op(b, op, xi, yr, part, span), span);
        default: {   // `==` and `!=`: both parts
            MirOperand re = scalar_op(b, op, xr, yr, ty, span), im = scalar_op(b, op, xi, yi, ty, span);
            return scalar_op(b, op == TOKEN_EQUAL_EQUAL ? TOKEN_AMPERSAND : TOKEN_PIPE, re, im, ty, span);
        }
    }
}

static MirOperand lower_complex_unary(MirBuilder *b, TokenType op, MirOperand x, HirType *ty, Span span) {
    MirOperand re = complex_part(b, x, 0, span), im = complex_part(b, x, 1, span);
    if (op == TOKEN_MINUS) re = negate(b, re, span);
    if (op == TOKEN_MINUS || op == TOKEN_TILDE) im = negate(b, im, span);   // `~z`: the conjugate
    return make_complex(b, ty, re, im, span);
}

static MirOperand lower_expr_to_operand(MirBuilder *b, const HirExpr *expr) {
    switch (expr->kind) {
        case HIR_EXPR_COMPLEX: {
            MirOperand re = lower_expr_to_operand(b, expr->binary.lhs);
            MirOperand im = lower_expr_to_operand(b, expr->binary.rhs);
            return make_complex(b, expr->type, re, im, expr->span);
        }
        case HIR_EXPR_INT_LIT:
            if (is_wide(expr->type)) {
                MirOperand v = { .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = expr->int_val };
                return make_wide(b, expr->type, wide_half(b, v, 0, false, expr->span),
                                 wide_half(b, v, 1, false, expr->span), expr->span);
            }
            return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = expr->int_val };
        case HIR_EXPR_FLOAT_LIT:
            if (expr->type->kind == HIR_TY_LONG_DOUBLE) {
                return (MirOperand){ .kind = MIR_OP_CONST_FLOAT, .type = expr->type, .ld_val = expr->ld_val };
            }
            return (MirOperand){ .kind = MIR_OP_CONST_FLOAT, .type = expr->type, .float_val = expr->float_val };
        case HIR_EXPR_LABEL_ADDR:   // A local symbol, which codegen takes the address of directly
        case HIR_EXPR_FUNC: {
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = {
                    .lhs = { .local = tmp },
                    .rhs = { .kind = MIR_RV_FUNC_ADDR, .global_name = expr->var.link_name }
                }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = { .local = tmp } };
        }
        case HIR_EXPR_STRING_LIT:
            return (MirOperand){ .kind = MIR_OP_CONST_STR, .type = expr->type, .str_val = expr->str_val,
                                 .str_len = expr->str_len };
        case HIR_EXPR_VAR:
        case HIR_EXPR_DEREF:
        case HIR_EXPR_FIELD: {
            MirPlace p = lower_lvalue_to_place(b, expr);
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = p };
        }
        case HIR_EXPR_ADDR_OF: {
            MirPlace target = lower_lvalue_to_place(b, expr->unary.operand);
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            MirPlace lhs = { .local = tmp };
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = { .lhs = lhs, .rhs = { .kind = MIR_RV_REF, .ref_place = target } }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
        case HIR_EXPR_VA_START:
        case HIR_EXPR_VA_ARG: {
            MirOperand ap = lower_expr_to_operand(b, expr->unary.operand);
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            MirPlace lhs = { .local = tmp };
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = {
                    .lhs = lhs,
                    .rhs = {
                        .kind = expr->kind == HIR_EXPR_VA_START ? MIR_RV_VA_START : MIR_RV_VA_ARG,
                        .va_ap = ap
                    }
                }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
        case HIR_EXPR_VA_END:
            // Nothing to release on x86_64; still evaluate the operand
            lower_expr_to_operand(b, expr->unary.operand);
            return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
        case HIR_EXPR_VA_COPY: {
            // A `va_list` is a plain 24-byte struct: copy it with memcpy(dst, src, 24)
            MirOperand *args = ARENA_ARRAY(b->arena, MirOperand, 3);
            args[0] = lower_expr_to_operand(b, expr->binary.lhs);
            args[1] = lower_expr_to_operand(b, expr->binary.rhs);
            HirType *int_ty = ARENA_NEW(b->arena, HirType);
            int_ty->kind = HIR_TY_INT;
            int_ty->size = 4;
            int_ty->align = 4;
            args[2] = (MirOperand){ .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 24 };
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = {
                    .lhs = { .local = tmp },
                    .rhs = {
                        .kind = MIR_RV_CALL,
                        .call = {
                            .func_name = intern_cstr(b->interner, "memcpy"),
                            .args = args,
                            .arg_count = 3,
                            .fixed_arg_count = 3
                        }
                    }
                }
            });
            return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
        }
        case HIR_EXPR_CAST: {
            MirOperand inner = lower_expr_to_operand(b, expr->unary.operand);
            if (expr->type->kind == HIR_TY_VOID) {
                // `(void)expr`: evaluated above, value discarded
                return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
            }
            if (is_complex(expr->type) || is_complex(inner.type) || is_wide(expr->type) || is_wide(inner.type)) {
                return convert_value(b, inner, expr->type, expr->span);
            }
            bool to_ptr = expr->type->kind == HIR_TY_POINTER;
            bool adds_const = to_ptr && expr->type->pointee->is_const &&
                              !(inner.type && inner.type->kind == HIR_TY_POINTER && inner.type->pointee->is_const);
            if (to_ptr && inner.type && inner.type->kind == HIR_TY_ARRAY && !adds_const) {
                // `(T *)arr`: decay into a pointer temp (copying an array place yields its address)
                MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
                MirPlace lhs = { .local = tmp };
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = expr->span,
                    .assign = { .lhs = lhs, .rhs = { .kind = MIR_RV_USE, .use = inner } }
                });
                return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
            }
            if (to_ptr && inner.type && inner.type->kind == HIR_TY_POINTER && !adds_const) {
                // Same bits, new pointee type: a plain copy, so ownership moves with it
                inner.type = expr->type;
                return inner;
            }
            // Numeric conversion, or `T *` -> `const T *` (a shared borrow for the checker)
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            MirPlace lhs = { .local = tmp };
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = { .lhs = lhs, .rhs = { .kind = MIR_RV_CAST, .cast_from = inner } }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
        case HIR_EXPR_UNARY: {
            MirOperand inner = lower_expr_to_operand(b, expr->unary.operand);
            if (is_complex(expr->type)) return lower_complex_unary(b, expr->unary.op, inner, expr->type, expr->span);
            if (is_wide(expr->type)) return lower_wide_unary(b, expr->unary.op, inner, expr->type, expr->span);
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            MirPlace lhs = { .local = tmp };
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = {
                    .lhs = lhs,
                    .rhs = { .kind = MIR_RV_UNARY, .unary = { .op = expr->unary.op, .operand = inner } }
                }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
        case HIR_EXPR_BINARY: {
            if (expr->binary.op == TOKEN_AMP_AMP || expr->binary.op == TOKEN_PIPE_PIPE) {
                // Short-circuit, as a condition does: `p && p->n && p->n->m` as a value also
                // tells the null checker what each operand found out
                MirPlace res = { .local = mir_new_temp(b, expr->type, expr->span) };
                MirBlockId ends[2] = { mir_new_block(b), mir_new_block(b) };   // False, true
                lower_cond(b, expr, ends[1], ends[0], expr->span);
                MirBlockId join_bb = mir_new_block(b);
                for (int i = 0; i < 2; i++) {
                    b->current_bb = ends[i];
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = {
                            .lhs = res,
                            .rhs = { .kind = MIR_RV_USE,
                                     .use = { .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = i } }
                        }
                    });
                    mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = expr->span, .goto_target = join_bb });
                }
                b->current_bb = join_bb;
                return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = res };
            }

            MirOperand lhs_op = lower_expr_to_operand(b, expr->binary.lhs);
            MirOperand rhs_op = lower_expr_to_operand(b, expr->binary.rhs);
            if (is_complex(lhs_op.type) || is_complex(rhs_op.type)) {
                return lower_complex_binary(b, expr->binary.op, lhs_op, rhs_op, expr->type, expr->span);
            }
            if (is_wide(lhs_op.type) || is_wide(rhs_op.type)) {
                return lower_wide_binary(b, expr->binary.op, lhs_op, rhs_op, expr->type, expr->span);
            }
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            MirPlace lhs = { .local = tmp };
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = {
                    .lhs = lhs,
                    .rhs = {
                        .kind = MIR_RV_BINARY,
                        .binary = { .op = expr->binary.op, .lhs = lhs_op, .rhs = rhs_op }
                    }
                }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
        case HIR_EXPR_COMMA:
            lower_expr_to_operand(b, expr->binary.lhs);
            return lower_expr_to_operand(b, expr->binary.rhs);
        case HIR_EXPR_COMPOUND:
            lower_stmt(b, expr->compound);
            return (MirOperand){
                .kind = MIR_OP_COPY, .type = expr->type, .place = { .local = expr->compound->local_decl.local_id }
            };
        case HIR_EXPR_STMT: {
            int outer = b->active_local_count;
            const HirStmt *body = expr->block.body;
            for (int i = 0; i < body->block.stmt_count; i++) lower_stmt(b, body->block.stmts[i]);
            MirOperand value = { .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
            if (expr->block.value) value = lower_expr_to_operand(b, expr->block.value);
            // Copied out before the locals that it is in, or leads to, are gone
            if (value.kind == MIR_OP_COPY && expr->type->kind != HIR_TY_VOID) {
                MirPlace from = value.place;
                if (from.deref || from.field || !b->body->locals[from.local].is_temp) {
                    value.place = (MirPlace){ .local = mir_new_temp(b, expr->type, expr->span) };
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->block.value->span,
                        .assign = { .lhs = value.place,
                                    .rhs = { .kind = MIR_RV_USE,
                                             .use = { .kind = MIR_OP_COPY, .type = value.type, .place = from } } }
                    });
                    value.type = expr->type;
                }
                b->body->locals[value.place.local].name = "({ ... })";   // For messages
            }
            end_scope(b, outer, expr->span);
            return value;
        }
        case HIR_EXPR_CONDITIONAL: {
            if (expr->conditional.known) {
                return lower_expr_to_operand(b, expr->conditional.known == 1 ? expr->conditional.then_expr
                                                                             : expr->conditional.else_expr);
            }
            bool is_void = expr->type->kind == HIR_TY_VOID;
            MirPlace res = { .local = mir_new_temp(b, expr->type, expr->span) };
            MirBlockId arms[2] = { mir_new_block(b), mir_new_block(b) };
            MirBlockId ends[2];
            lower_cond(b, expr->conditional.cond, arms[0], arms[1], expr->span);
            for (int i = 0; i < 2; i++) {
                b->current_bb = arms[i];
                MirOperand val = lower_expr_to_operand(b, i == 0 ? expr->conditional.then_expr
                                                                 : expr->conditional.else_expr);
                if (!is_void) {
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = { .lhs = res, .rhs = { .kind = MIR_RV_USE, .use = val } }
                    });
                }
                ends[i] = b->current_bb;
            }
            // Numbered after the blocks inside the arms, so the dataflow passes, which go
            // in block order, need not repeat for each level of a nested `?:`
            MirBlockId join_bb = mir_new_block(b);
            for (int i = 0; i < 2; i++) {
                b->current_bb = ends[i];
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = expr->span, .goto_target = join_bb });
            }
            b->current_bb = join_bb;
            if (is_void) return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = res };
        }
        case HIR_EXPR_ASSIGN: {
            MirPlace target = lower_lvalue_to_place(b, expr->assign.target);
            MirOperand rhs_op = lower_expr_to_operand(b, expr->assign.value);

            // Desugar compound assignment (`x += y`) into `x = x + y`
            if (expr->assign.op != TOKEN_EQUAL) {
                TokenType bin_op;
                switch (expr->assign.op) {
                    case TOKEN_PLUS_EQUAL:    bin_op = TOKEN_PLUS; break;
                    case TOKEN_MINUS_EQUAL:   bin_op = TOKEN_MINUS; break;
                    case TOKEN_STAR_EQUAL:    bin_op = TOKEN_STAR; break;
                    case TOKEN_SLASH_EQUAL:   bin_op = TOKEN_SLASH; break;
                    case TOKEN_PERCENT_EQUAL: bin_op = TOKEN_PERCENT; break;
                    case TOKEN_AMP_EQUAL:     bin_op = TOKEN_AMPERSAND; break;
                    case TOKEN_PIPE_EQUAL:    bin_op = TOKEN_PIPE; break;
                    case TOKEN_CARET_EQUAL:   bin_op = TOKEN_CARET; break;
                    case TOKEN_LSHIFT_EQUAL:  bin_op = TOKEN_LSHIFT; break;
                    case TOKEN_RSHIFT_EQUAL:  bin_op = TOKEN_RSHIFT; break;
                    default:
                        fprintf(stderr, "internal error: unhandled compound assignment operator %d\n",
                                (int)expr->assign.op);
                        abort();
                }

                MirOperand cur_val = { .kind = MIR_OP_COPY, .type = expr->type, .place = target };
                if (expr->assign.op_type) {
                    // In complex type `c`; a real target or value takes part as a real number
                    HirType *c = expr->assign.op_type;
                    MirOperand cur = convert_value(b, cur_val, is_complex(expr->type) ? c : complex_part_type(c),
                                                   expr->span);
                    MirOperand r = lower_complex_binary(b, bin_op, cur, rhs_op, c, expr->span);
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = { .lhs = target,
                                    .rhs = { .kind = MIR_RV_USE, .use = convert_value(b, r, expr->type, expr->span) } }
                    });
                    return copy_assigned_value(b, expr, target);
                }
                MirOperand result = cur_val;
                if (expr->assign.yields_old) result = copy_assigned_value(b, expr, target);
                HirType *op_ty = rhs_op.type;
                if (is_wide(op_ty) || is_wide(expr->type)) {
                    // In `__int128`, the type the checker gave the value, and back to the target's
                    HirType *in = is_wide(op_ty) ? op_ty : expr->type;
                    MirOperand r = lower_wide_binary(b, bin_op, convert_value(b, cur_val, in, expr->span), rhs_op,
                                                     in, expr->span);
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = { .lhs = target,
                                    .rhs = { .kind = MIR_RV_USE, .use = convert_value(b, r, expr->type, expr->span) } }
                    });
                    return expr->assign.yields_old ? result : copy_assigned_value(b, expr, target);
                }
                // The type checker gave the value the type to compute in; when the target's
                // type differs (in kind or signedness), convert there and back
                bool numeric_op = op_ty && (hir_is_integer(op_ty) || op_ty->kind == HIR_TY_FLOAT ||
                                            op_ty->kind == HIR_TY_DOUBLE || op_ty->kind == HIR_TY_LONG_DOUBLE);
                bool widen = expr->type && op_ty && numeric_op &&
                             (expr->type->kind != op_ty->kind ||
                              expr->type->is_unsigned != op_ty->is_unsigned) &&
                             expr->type->kind != HIR_TY_POINTER && expr->type->kind != HIR_TY_ARRAY;
                if (widen) {
                    // e.g. `int i; i += 0.5;` computes `(double)i + 0.5`, then converts to `int`
                    MirPlace wide_cur = { .local = mir_new_temp(b, op_ty, expr->span) };
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = { .lhs = wide_cur, .rhs = { .kind = MIR_RV_CAST, .cast_from = cur_val } }
                    });
                    MirPlace wide_res = { .local = mir_new_temp(b, op_ty, expr->span) };
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = {
                            .lhs = wide_res,
                            .rhs = {
                                .kind = MIR_RV_BINARY,
                                .binary = {
                                    .op = bin_op,
                                    .lhs = { .kind = MIR_OP_COPY, .type = op_ty, .place = wide_cur },
                                    .rhs = rhs_op
                                }
                            }
                        }
                    });
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = expr->span,
                        .assign = {
                            .lhs = target,
                            .rhs = {
                                .kind = MIR_RV_CAST,
                                .cast_from = { .kind = MIR_OP_COPY, .type = op_ty, .place = wide_res }
                            }
                        }
                    });
                    return expr->assign.yields_old ? result : copy_assigned_value(b, expr, target);
                }
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = expr->span,
                    .assign = {
                        .lhs = target,
                        .rhs = {
                            .kind = MIR_RV_BINARY,
                            .binary = { .op = bin_op, .lhs = cur_val, .rhs = rhs_op }
                        }
                    }
                });
                return expr->assign.yields_old ? result : copy_assigned_value(b, expr, target);
            } else {
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = expr->span,
                    .assign = { .lhs = target, .rhs = { .kind = MIR_RV_USE, .use = rhs_op } }
                });
            }
            return copy_assigned_value(b, expr, target);
        }
        case HIR_EXPR_CALL: {
            MirLocalId callee = 0;
            if (expr->call.callee) callee = lower_pointer_to_local(b, expr->call.callee);
            MirOperand *args = NULL;
            if (expr->call.arg_count > 0) {
                args = ARENA_ARRAY(b->arena, MirOperand, (size_t)expr->call.arg_count);
                for (int i = 0; i < expr->call.arg_count; i++) {
                    args[i] = lower_expr_to_operand(b, expr->call.args[i]);
                }
            }
            MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
            MirPlace lhs = { .local = tmp };
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN,
                .span = expr->span,
                .assign = {
                    .lhs = lhs,
                    .rhs = {
                        .kind = MIR_RV_CALL,
                        .call = {
                            .is_indirect = expr->call.callee != NULL,
                            .callee = callee,
                            .func_name = expr->call.func_name,
                            .link_name = expr->call.link_name,
                            .args = args,
                            .arg_count = expr->call.arg_count,
                            .fixed_arg_count = expr->call.fixed_arg_count,
                            .has_varargs = expr->call.has_varargs,
                            .is_noreturn = expr->call.is_noreturn || is_noreturn_func(expr->call.func_name),
                            .asm_info = expr->call.asm_info,
                            .atomic_op = expr->call.atomic_op,
                            .result_type = expr->type
                        }
                    }
                }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
    }
    return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
}

// Whether `e` is a comparison or a logical operator, whose value is 0 or 1
static bool is_truth_value(const HirExpr *e) {
    if (e->kind == HIR_EXPR_UNARY) return e->unary.op == TOKEN_BANG;
    if (e->kind != HIR_EXPR_BINARY) return false;
    switch (e->binary.op) {
        case TOKEN_EQUAL_EQUAL: case TOKEN_BANG_EQUAL: case TOKEN_LT: case TOKEN_GT: case TOKEN_LT_EQUAL:
        case TOKEN_GT_EQUAL: case TOKEN_AMP_AMP: case TOKEN_PIPE_PIPE:
            return true;
        default:
            return false;
    }
}

// Lower a condition straight into control flow: `a && b`, `a || b` and `!a` become
// branches instead of a 0/1 value. Each operand then gets its own `switchInt`,
// which lets the null checker see that `p` is non-null inside `if (p && p->n)`.
static void lower_cond(MirBuilder *b, const HirExpr *cond, MirBlockId then_bb,
                       MirBlockId else_bb, Span span) {
    if (cond->kind == HIR_EXPR_COMMA) {   // `while (c = next(), c != 0)`
        lower_expr_to_operand(b, cond->binary.lhs);
        lower_cond(b, cond->binary.rhs, then_bb, else_bb, span);
        return;
    }
    if (cond->kind == HIR_EXPR_BINARY &&
        (cond->binary.op == TOKEN_AMP_AMP || cond->binary.op == TOKEN_PIPE_PIPE)) {
        MirBlockId mid = mir_new_block(b);
        if (cond->binary.op == TOKEN_AMP_AMP) {
            lower_cond(b, cond->binary.lhs, mid, else_bb, span);
        } else {
            lower_cond(b, cond->binary.lhs, then_bb, mid, span);
        }
        b->current_bb = mid;
        lower_cond(b, cond->binary.rhs, then_bb, else_bb, span);
        return;
    }
    if (cond->kind == HIR_EXPR_BINARY && (cond->binary.op == TOKEN_BANG_EQUAL || cond->binary.op == TOKEN_EQUAL_EQUAL) &&
        cond->binary.rhs->kind == HIR_EXPR_INT_LIT && cond->binary.rhs->int_val == 0 && is_truth_value(cond->binary.lhs)) {
        // `(p == NULL) != 0`, as gcc's `__builtin_expect((p == NULL) != 0, 0)` in Lua's
        // `l_unlikely`: the comparison itself, without its 0/1 value
        bool same = cond->binary.op == TOKEN_BANG_EQUAL;
        lower_cond(b, cond->binary.lhs, same ? then_bb : else_bb, same ? else_bb : then_bb, span);
        return;
    }
    if (cond->kind == HIR_EXPR_UNARY && cond->unary.op == TOKEN_BANG) {
        lower_cond(b, cond->unary.operand, else_bb, then_bb, span);
        return;
    }
    if (cond->kind == HIR_EXPR_CAST && hir_is_integer(cond->type) && cond->unary.operand->type &&
        (hir_is_integer(cond->unary.operand->type) || cond->unary.operand->type->kind == HIR_TY_POINTER) &&
        (cond->type->kind == HIR_TY_BOOL || cond->type->size >= cond->unary.operand->type->size)) {
        // A widening cast keeps whether the value is 0, as in `__builtin_expect(!!(p && q), 1)`:
        // test the operand, so that what it says about `p` and `q` is seen
        lower_cond(b, cond->unary.operand, then_bb, else_bb, span);
        return;
    }
    if (cond->kind == HIR_EXPR_CONDITIONAL && !cond->conditional.known) {
        // `is_int(v) ? (n = v->i, 1) : 0`: each arm goes on by itself, so `n` is set in the
        // code that only runs when the result is 1
        MirBlockId arms[2] = { mir_new_block(b), mir_new_block(b) };
        lower_cond(b, cond->conditional.cond, arms[0], arms[1], span);
        for (int i = 0; i < 2; i++) {
            const HirExpr *arm = i == 0 ? cond->conditional.then_expr : cond->conditional.else_expr;
            b->current_bb = arms[i];
            while (arm->kind == HIR_EXPR_COMMA) {
                lower_expr_to_operand(b, arm->binary.lhs);
                arm = arm->binary.rhs;
            }
            if (arm->kind == HIR_EXPR_INT_LIT) {
                mir_terminate(b, (MirTerminator){
                    .kind = MIR_TERM_GOTO, .span = span, .goto_target = arm->int_val != 0 ? then_bb : else_bb
                });
            } else {
                lower_cond(b, arm, then_bb, else_bb, span);
            }
        }
        return;
    }
    MirOperand op = lower_expr_to_operand(b, cond);
    mir_terminate(b, (MirTerminator){
        .kind = MIR_TERM_SWITCH_INT,
        .span = span,
        .switch_int = { .cond = op, .then_bb = then_bb, .else_bb = else_bb }
    });
}

static void push_init_store(MirBuilder *b, MirLocalId id, const HirType *whole, HirField part, MirOperand value,
                            Span span) {
    MirPlace place = { .local = id };
    if (whole->kind == HIR_TY_STRUCT || whole->kind == HIR_TY_ARRAY) {
        // A made-up field: it lets a place reach any part of the variable
        place.field = ARENA_NEW(b->arena, HirField);
        *place.field = part;
        place.field->name = "(initializer)";
        place.field->span = span;
    }
    mir_push_stmt(b, (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = span,
        .assign = { .lhs = place, .rhs = { .kind = MIR_RV_USE, .use = value } }
    });
}

// `T x = { ... };`: clear all of `x`, then store each value
static void lower_init_list(MirBuilder *b, const HirStmt *stmt) {
    MirLocalId id = stmt->local_decl.local_id;
    const HirType *whole = stmt->local_decl.type;
    mir_push_stmt(b, (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = stmt->span,
        .assign = { .lhs = { .local = id }, .rhs = { .kind = MIR_RV_ZERO } }
    });
    for (int i = 0; i < stmt->local_decl.item_count; i++) {
        const HirInitItem *item = &stmt->local_decl.items[i];
        const HirExpr *v = item->value;
        if (item->type->kind != HIR_TY_ARRAY) {
            HirField part = { .type = item->type, .offset = item->offset,
                              .bit_width = item->bit_width, .bit_offset = item->bit_offset };
            push_init_store(b, id, whole, part, lower_expr_to_operand(b, v), v->span);
            continue;
        }
        // A string, stored in pieces of up to 8 bytes; pieces of only zeros are in place already
        size_t len = v->str_len < item->type->size ? v->str_len : item->type->size;
        for (size_t at = 0, n; at < len; at += n) {
            n = item->type->size - at >= 8 ? 8 : item->type->size - at >= 4 ? 4 : item->type->size - at >= 2 ? 2 : 1;
            unsigned long long bits = 0;
            for (size_t k = 0; k < n && at + k < len; k++) {
                bits |= (unsigned long long)(unsigned char)v->str_val[at + k] << (8 * k);
            }
            if (bits == 0) continue;
            HirType *ty = ARENA_NEW(b->arena, HirType);
            ty->kind = n == 8 ? HIR_TY_LONG : n == 4 ? HIR_TY_INT : n == 2 ? HIR_TY_SHORT : HIR_TY_CHAR;
            ty->size = ty->align = n;
            MirOperand piece = { .kind = MIR_OP_CONST_INT, .type = ty, .int_val = hir_int_normalize(ty, bits) };
            push_init_store(b, id, whole, (HirField){ .type = ty, .offset = item->offset + at }, piece, v->span);
        }
    }
}

// The condition of a loop. A constant one is a plain jump, so that the checker knows that
// `do { ... } while (0)` runs once and that `while (1)` only ends at a `break`.
static void lower_loop_cond(MirBuilder *b, const HirExpr *cond, MirBlockId body_bb,
                            MirBlockId exit_bb, Span span) {
    if (cond->kind != HIR_EXPR_INT_LIT) {
        lower_cond(b, cond, body_bb, exit_bb, span);
        return;
    }
    mir_terminate(b, (MirTerminator){
        .kind = MIR_TERM_GOTO, .span = span, .goto_target = cond->int_val ? body_bb : exit_bb
    });
}

// The point of label `name`, made on its first use
static JumpPoint *find_jump_label(MirBuilder *b, InternedStr name) {
    JumpPoint *all = b->labels.data;
    for (size_t i = 0; i < b->labels.len; i++) {
        if (all[i].label == name) return &all[i];
    }
    MirBlockId bb = mir_new_block(b);
    ARENA_VEC_PUSH(b->arena, b->labels, JumpPoint) = (JumpPoint){ .label = name, .bb = bb };
    all = b->labels.data;
    return &all[b->labels.len - 1];
}

static const MirLocalId *copy_active_locals(MirBuilder *b) {
    size_t n = (size_t)b->active_local_count;
    MirLocalId *copy = ARENA_ARRAY(b->arena, MirLocalId, n + 1);
    if (n > 0) memcpy(copy, b->active_locals, n * sizeof(MirLocalId));
    return copy;
}

// Ends the scope of the locals that each `goto` leaves: those not in scope at its label
static void finish_gotos(MirBuilder *b) {
    const JumpPoint *gotos = b->gotos.data;
    for (size_t g = 0; g < b->gotos.len; g++) {
        const JumpPoint *to = find_jump_label(b, gotos[g].label);
        int common = 0;
        while (common < gotos[g].active_count && common < to->active_count &&
               gotos[g].active[common] == to->active[common]) common++;
        b->current_bb = gotos[g].bb;
        for (int i = gotos[g].active_count - 1; i >= common; i--) {
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_STORAGE_DEAD, .span = gotos[g].span, .dead_local = gotos[g].active[i]
            });
        }
        mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = gotos[g].span, .goto_target = to->bb });
    }
}

// The tests of `goto *p` from block `start`, where locals `active` are in scope: `p` (local
// `p`) against the address of each label that `&&label` takes but the last, each followed by
// a `goto` to that label, which finish_gotos completes. Every analysis sees the jumps as
// plain ones. Code generation jumps through `p` instead, when nothing has to be done on the
// way (see emit_computed_goto).
static void lower_dispatch(MirBuilder *b, MirBlockId start, const MirLocalId *active, int active_count,
                           MirLocalId p, Span span) {
    const HirFunction *fn = b->fn;
    HirType *ptr = b->body->locals[p].type;
    b->current_bb = start;
    for (int i = 0; i < fn->label_addr_count; i++) {
        MirBlockId else_bb = 0;
        if (i + 1 < fn->label_addr_count) {
            MirLocalId addr = mir_new_temp(b, ptr, span);
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN, .span = span,
                .assign = { .lhs = { .local = addr }, .rhs = { .kind = MIR_RV_FUNC_ADDR, .global_name = fn->label_syms[i] } }
            });
            HirType *int_ty = ARENA_NEW(b->arena, HirType);
            int_ty->kind = HIR_TY_INT;
            int_ty->size = int_ty->align = 4;
            MirLocalId same = mir_new_temp(b, int_ty, span);
            mir_push_stmt(b, (MirStmt){
                .kind = MIR_STMT_ASSIGN, .span = span,
                .assign = { .lhs = { .local = same }, .rhs = { .kind = MIR_RV_BINARY, .binary = {
                    .op = TOKEN_EQUAL_EQUAL,
                    .lhs = { .kind = MIR_OP_COPY, .type = ptr, .place = { .local = p } },
                    .rhs = { .kind = MIR_OP_COPY, .type = ptr, .place = { .local = addr } } } } }
            });
            MirBlockId then_bb = mir_new_block(b);
            else_bb = mir_new_block(b);
            mir_terminate(b, (MirTerminator){
                .kind = MIR_TERM_SWITCH_INT, .span = span,
                .switch_int = { .cond = { .kind = MIR_OP_COPY, .type = int_ty, .place = { .local = same } },
                                .then_bb = then_bb, .else_bb = else_bb, .is_computed_goto = true }
            });
            b->current_bb = then_bb;
        }
        // The last label is the only one left: `p` points nowhere else
        ARENA_VEC_PUSH(b->arena, b->gotos, JumpPoint) = (JumpPoint){
            fn->label_addrs[i], b->current_bb, span, active, active_count
        };
        find_jump_label(b, fn->label_addrs[i]);
        if (else_bb) b->current_bb = else_bb;
    }
}

// gcc's `goto *p;`: `p` goes to the function's one local for it, and the block ends;
// finish_computed_gotos adds the tests
static void lower_computed_goto(MirBuilder *b, const HirStmt *stmt) {
    Span span = stmt->span;
    MirOperand target = lower_expr_to_operand(b, stmt->jump.target);
    if (!b->has_computed_target) {
        b->computed_target = mir_new_temp(b, stmt->jump.target->type, span);
        b->has_computed_target = true;
    }
    mir_push_stmt(b, (MirStmt){
        .kind = MIR_STMT_ASSIGN, .span = span,
        .assign = { .lhs = { .local = b->computed_target }, .rhs = { .kind = MIR_RV_USE, .use = target } }
    });
    ARENA_VEC_PUSH(b->arena, b->computed_gotos, JumpPoint) = (JumpPoint){
        NULL, b->current_bb, span, copy_active_locals(b), b->active_local_count
    };
    // Code after it is not reached
    b->current_bb = mir_new_block(b);
    mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = span, .goto_target = b->current_bb });
}

// The tests of each `goto *p`. When every label whose address is taken has the same locals
// in scope, as in an interpreter's loop, the jumps share one chain of tests, which a jump
// to leaves the locals that a jump to any of the labels would leave. Else each has its own,
// whose size grows with the number of labels.
static void finish_computed_gotos(MirBuilder *b) {
    const HirFunction *fn = b->fn;
    const JumpPoint *sites = b->computed_gotos.data;
    if (b->computed_gotos.len == 0 || fn->label_addr_count == 0) return;
    const JumpPoint *first = find_jump_label(b, fn->label_addrs[0]);
    bool shared = b->computed_gotos.len > 1;
    for (int i = 1; i < fn->label_addr_count && shared; i++) {
        const JumpPoint *l = find_jump_label(b, fn->label_addrs[i]);
        shared = l->active_count == first->active_count &&
                 memcmp(l->active, first->active, (size_t)first->active_count * sizeof(MirLocalId)) == 0;
    }
    if (!shared) {
        for (size_t g = 0; g < b->computed_gotos.len; g++) {
            lower_dispatch(b, sites[g].bb, sites[g].active, sites[g].active_count, b->computed_target, sites[g].span);
        }
        return;
    }
    MirBlockId dispatch = mir_new_block(b);
    InternedStr name = intern_cstr(b->interner, "(goto *)");   // Not a C label
    JumpPoint *point = find_jump_label(b, name);
    point->bb = dispatch;
    point->active = first->active;
    point->active_count = first->active_count;
    for (size_t g = 0; g < b->computed_gotos.len; g++) {
        ARENA_VEC_PUSH(b->arena, b->gotos, JumpPoint) = (JumpPoint){
            name, sites[g].bb, sites[g].span, sites[g].active, sites[g].active_count
        };
    }
    lower_dispatch(b, dispatch, first->active, first->active_count, b->computed_target, sites[0].span);
}

static bool has_label(const HirStmt *s) {
    if (!s) return false;
    switch (s->kind) {
        case HIR_STMT_LABEL: return true;
        case HIR_STMT_BLOCK:
            for (int i = 0; i < s->block.stmt_count; i++) {
                if (has_label(s->block.stmts[i])) return true;
            }
            return false;
        case HIR_STMT_IF:    return has_label(s->if_stmt.then_branch) || has_label(s->if_stmt.else_branch);
        case HIR_STMT_WHILE: return has_label(s->while_stmt.body);
        case HIR_STMT_SWITCH:
            for (int c = 0; c < s->switch_stmt.case_count; c++) {
                for (int i = 0; i < s->switch_stmt.cases[c].stmt_count; i++) {
                    if (has_label(s->switch_stmt.cases[c].stmts[i])) return true;
                }
            }
            return false;
        default: return false;
    }
}

static void lower_stmt(MirBuilder *b, const HirStmt *stmt) {
    if (!stmt) return;
    if (mir_block_terminated(b, b->current_bb)) {
        // Code that is never reached, unless a `goto` leads to a label in it. A declaration
        // still counts: its variable is in scope after such a label.
        bool is_group = stmt->kind == HIR_STMT_BLOCK && stmt->block.is_decl_group;
        if (stmt->kind != HIR_STMT_LOCAL_DECL && !is_group && !has_label(stmt)) return;
        if (stmt->kind == HIR_STMT_IF || stmt->kind == HIR_STMT_WHILE || stmt->kind == HIR_STMT_SWITCH) {
            b->current_bb = mir_new_block(b);
        }
    }

    switch (stmt->kind) {
        case HIR_STMT_BLOCK: {
            int saved_active = b->active_local_count;
            for (int i = 0; i < stmt->block.stmt_count; i++) {
                lower_stmt(b, stmt->block.stmts[i]);
            }
            if (stmt->block.is_decl_group) break;   // Its locals belong to the enclosing block
            end_scope(b, saved_active, stmt->span);
            break;
        }

        case HIR_STMT_LOCAL_DECL: {
            MirLocalId id = stmt->local_decl.local_id;
            b->body->locals[id].name = stmt->local_decl.name;
            b->body->locals[id].type = stmt->local_decl.type;
            b->body->locals[id].span = stmt->span;

            bool is_dead = mir_block_terminated(b, b->current_bb);
            if (stmt->local_decl.has_init_list && !is_dead) lower_init_list(b, stmt);
            if (stmt->local_decl.init && !is_dead) {
                MirOperand init_op = lower_expr_to_operand(b, stmt->local_decl.init);
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = stmt->span,
                    .assign = {
                        .lhs = { .local = id },
                        .rhs = { .kind = MIR_RV_USE, .use = init_op }
                    }
                });
            }
            push_active_local(b, id);
            break;
        }

        case HIR_STMT_EXPR:
            (void)lower_expr_to_operand(b, stmt->expr_stmt.expr);
            break;

        case HIR_STMT_IF: {
            MirBlockId then_bb = mir_new_block(b);
            MirBlockId else_bb = mir_new_block(b);
            MirBlockId join_bb = mir_new_block(b);
            lower_cond(b, stmt->if_stmt.cond, then_bb, else_bb, stmt->span);

            // Lower `then` branch
            b->current_bb = then_bb;
            lower_stmt(b, stmt->if_stmt.then_branch);
            if (!mir_block_terminated(b, b->current_bb)) {
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = join_bb });
            }

            // Lower `else` branch
            b->current_bb = else_bb;
            if (stmt->if_stmt.else_branch) {
                lower_stmt(b, stmt->if_stmt.else_branch);
            }
            if (!mir_block_terminated(b, b->current_bb)) {
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = join_bb });
            }

            b->current_bb = join_bb;
            break;
        }

        case HIR_STMT_WHILE: {
            MirBlockId cond_bb = mir_new_block(b);
            MirBlockId body_bb = mir_new_block(b);
            MirBlockId step_bb = stmt->while_stmt.step ? mir_new_block(b) : cond_bb;
            MirBlockId exit_bb = mir_new_block(b);

            mir_terminate(b, (MirTerminator){
                .kind = MIR_TERM_GOTO, .span = stmt->span,
                .goto_target = stmt->while_stmt.is_do ? body_bb : cond_bb
            });

            // Condition header block
            b->current_bb = cond_bb;
            lower_loop_cond(b, stmt->while_stmt.cond, body_bb, exit_bb, stmt->span);

            // Push loop targets (`continue` jumps to `step_bb` so `for`-loop `i++` still runs!)
            push_ctrl(b, (ControlTarget){
                .break_bb = exit_bb,
                .continue_bb = step_bb,
                .active_local_depth = b->active_local_count
            });

            // Loop body block -> jumps to step_bb (which is cond_bb if no step)
            b->current_bb = body_bb;
            lower_stmt(b, stmt->while_stmt.body);
            if (!mir_block_terminated(b, b->current_bb)) {
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = step_bb });
            }

            if (b->ctrl_top >= 0) b->ctrl_top--;

            // Step block (`i++`) -> jumps back to cond_bb
            if (stmt->while_stmt.step) {
                b->current_bb = step_bb;
                lower_stmt(b, stmt->while_stmt.step);
                if (!mir_block_terminated(b, b->current_bb)) {
                    mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = cond_bb });
                }
            }

            b->current_bb = exit_bb;
            break;
        }

        case HIR_STMT_SWITCH: {
            MirOperand cond_op = lower_expr_to_operand(b, stmt->switch_stmt.cond);
            int ccount = stmt->switch_stmt.case_count;
            MirBlockId exit_bb = mir_new_block(b);

            if (ccount == 0) {
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = exit_bb });
                b->current_bb = exit_bb;
                break;
            }

            // Pre-create one target block per `case` / `default` arm
            MirBlockId *case_bbs = ARENA_ARRAY(b->arena, MirBlockId, (size_t)ccount);
            MirBlockId default_bb = exit_bb;
            for (int c = 0; c < ccount; c++) {
                case_bbs[c] = mir_new_block(b);
                if (stmt->switch_stmt.cases[c].is_default) {
                    default_bb = case_bbs[c];
                }
            }

            HirType *int_ty = ARENA_NEW(b->arena, HirType);
            int_ty->kind = HIR_TY_INT;
            int_ty->size = 4;
            int_ty->align = 4;

            // Emit dispatch chain of `cond == case_val` comparisons
            for (int c = 0; c < ccount; c++) {
                HirSwitchCase hc = stmt->switch_stmt.cases[c];
                if (hc.is_default || hc.is_unlabeled) continue;

                MirBlockId next_check_bb = mir_new_block(b);
                MirLocalId cmp_tmp = mir_new_temp(b, int_ty, hc.span);
                MirOperand val_op = {
                    .kind = MIR_OP_CONST_INT,
                    .type = stmt->switch_stmt.cond->type,
                    .int_val = hc.case_val
                };

                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = hc.span,
                    .assign = {
                        .lhs = { .local = cmp_tmp },
                        .rhs = {
                            .kind = MIR_RV_BINARY,
                            .binary = { .op = TOKEN_EQUAL_EQUAL, .lhs = cond_op, .rhs = val_op }
                        }
                    }
                });

                mir_terminate(b, (MirTerminator){
                    .kind = MIR_TERM_SWITCH_INT,
                    .span = hc.span,
                    .switch_int = {
                        .cond = { .kind = MIR_OP_COPY, .type = int_ty, .place = { .local = cmp_tmp } },
                        .then_bb = case_bbs[c],
                        .else_bb = next_check_bb,
                        .is_case = true
                    }
                });

                b->current_bb = next_check_bb;
            }

            // Fallthrough of dispatch chain jumps to `default:` (or `exit_bb` if no default)
            mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = default_bb });

            // Push `switch` target (`break` exits switch; `continue` targets enclosing loop)
            push_ctrl(b, (ControlTarget){
                .break_bb = exit_bb,
                .continue_bb = UINT32_MAX,
                .active_local_depth = b->active_local_count
            });

            // Lower each case body; if it doesn't `break`/`return`, fall through to the next case!
            for (int c = 0; c < ccount; c++) {
                b->current_bb = case_bbs[c];
                HirSwitchCase hc = stmt->switch_stmt.cases[c];
                for (int s = 0; s < hc.stmt_count; s++) {
                    lower_stmt(b, hc.stmts[s]);
                }
                if (!mir_block_terminated(b, b->current_bb)) {
                    MirBlockId fallthrough = (c + 1 < ccount) ? case_bbs[c + 1] : exit_bb;
                    mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = hc.span, .goto_target = fallthrough });
                }
            }

            if (b->ctrl_top >= 0) b->ctrl_top--;
            b->current_bb = exit_bb;
            break;
        }

        case HIR_STMT_GOTO:
            if (stmt->jump.target && b->fn->label_addr_count > 0) {
                lower_computed_goto(b, stmt);
                break;
            }
            if (!stmt->jump.label) break;
            ARENA_VEC_PUSH(b->arena, b->gotos, JumpPoint) = (JumpPoint){
                stmt->jump.label, b->current_bb, stmt->span, copy_active_locals(b), b->active_local_count
            };
            find_jump_label(b, stmt->jump.label);
            // Ends this block; finish_gotos fills in the rest once the label is known
            b->current_bb = mir_new_block(b);
            mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = b->current_bb });
            break;

        case HIR_STMT_LABEL: {
            JumpPoint *label = find_jump_label(b, stmt->jump.label);
            label->active = copy_active_locals(b);
            label->active_count = b->active_local_count;
            MirBlockId bb = label->bb;
            mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = bb });
            b->current_bb = bb;
            lower_stmt(b, stmt->jump.body);
            break;
        }

        case HIR_STMT_BREAK: {
            if (b->ctrl_top >= 0) {
                ControlTarget target = b->ctrl_stack[b->ctrl_top];
                for (int i = b->active_local_count - 1; i >= target.active_local_depth; i--) {
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_STORAGE_DEAD,
                        .span = stmt->span,
                        .dead_local = b->active_locals[i]
                    });
                }
                mir_terminate(b, (MirTerminator){
                    .kind = MIR_TERM_GOTO,
                    .span = stmt->span,
                    .goto_target = target.break_bb
                });
            }
            break;
        }

        case HIR_STMT_CONTINUE: {
            for (int t = b->ctrl_top; t >= 0; t--) {
                if (b->ctrl_stack[t].continue_bb != UINT32_MAX) {
                    ControlTarget target = b->ctrl_stack[t];
                    for (int i = b->active_local_count - 1; i >= target.active_local_depth; i--) {
                        mir_push_stmt(b, (MirStmt){
                            .kind = MIR_STMT_STORAGE_DEAD,
                            .span = stmt->span,
                            .dead_local = b->active_locals[i]
                        });
                    }
                    mir_terminate(b, (MirTerminator){
                        .kind = MIR_TERM_GOTO,
                        .span = stmt->span,
                        .goto_target = target.continue_bb
                    });
                    break;
                }
            }
            break;
        }

        case HIR_STMT_RETURN: {
            MirOperand val = {0};
            bool has_val = false;
            if (stmt->return_stmt.value) {
                val = lower_expr_to_operand(b, stmt->return_stmt.value);
                has_val = true;
                // Read `*p` / `s.f` now, while every local they may point into is still live
                if (val.kind == MIR_OP_COPY &&
                    (val.place.deref || val.place.field || val.type->kind == HIR_TY_ARRAY)) {
                    // An array becomes a pointer to it, which dangles if the array is a local
                    bool is_array = val.type->kind == HIR_TY_ARRAY;
                    HirType *ty = is_array ? b->body->return_type : val.type;
                    MirRvalue rhs = { .kind = MIR_RV_USE, .use = val };
                    if (is_array && !val.place.deref) rhs = (MirRvalue){ .kind = MIR_RV_REF, .ref_place = val.place };
                    MirPlace tmp = { .local = mir_new_temp(b, ty, stmt->span) };
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = stmt->span,
                        .assign = { .lhs = tmp, .rhs = rhs }
                    });
                    val = (MirOperand){ .kind = MIR_OP_COPY, .type = ty, .place = tmp };
                }
            }
            // Emit StorageDead for all active locals before returning!
            for (int i = b->active_local_count - 1; i >= 0; i--) {
                // Skip the local being returned directly so it isn't marked dead before move
                if (has_val && val.kind == MIR_OP_COPY &&
                    !val.place.deref && !val.place.field &&
                    val.place.local == b->active_locals[i]) {
                    continue;
                }
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_STORAGE_DEAD,
                    .span = stmt->span,
                    .dead_local = b->active_locals[i]
                });
            }
            mir_terminate(b, (MirTerminator){
                .kind = MIR_TERM_RETURN,
                .span = stmt->span,
                .return_val = val,
                .has_return_val = has_val
            });
            break;
        }
    }
}

static bool is_malloc_call(MirRvalue rhs);
struct ResultFlows;
static bool allocator_is_nonnull(const struct ResultFlows *flows, const MirRvalue *call);
static bool is_free_call(MirRvalue rhs);

// Library functions that may run code of the program that they are not given as an argument:
// `raise` and `kill` run signal handlers, and `fork` the handlers of `pthread_atfork`. Once
// the program makes a stream of its own functions (`fopencookie`), or a `printf` format of its
// own (`register_printf_specifier`), any stdio call may run them too.
static bool is_callback_call(const char *name, bool own_streams) {
    static const char *const always[] = { "raise", "kill", "killpg", "pthread_kill", "sigqueue", "fork" };
    static const char *const stdio[] = {
        "printf", "fprintf", "vprintf", "vfprintf", "sprintf", "snprintf", "vsprintf", "vsnprintf", "asprintf",
        "vasprintf", "dprintf", "vdprintf", "puts", "fputs", "putchar", "fputc", "putc", "fwrite", "fflush",
        "getchar", "fgetc", "getc", "ungetc", "fgets", "fread", "scanf", "fscanf", "vscanf", "vfscanf", "getline",
        "getdelim", "fclose", "fseek", "fseeko", "ftell", "ftello", "rewind", "fgetpos", "fsetpos", "setvbuf",
        "setbuf", "perror", "freopen", "fputws", "fgetws", "putwc", "getwc", "fwprintf", "wprintf",
    };
    for (size_t i = 0; i < sizeof(always) / sizeof(always[0]); i++) {
        if (strcmp(name, always[i]) == 0) return true;
    }
    for (size_t i = 0; own_streams && i < sizeof(stdio) / sizeof(stdio[0]); i++) {
        if (strcmp(name, stdio[i]) == 0) return true;
    }
    return false;
}

static void mark_callbacks(MirModule *mod) {
    static const char *const makers[] = {
        "fopencookie", "funopen", "register_printf_function", "register_printf_specifier", "register_printf_modifier",
        "register_printf_type",
    };
    bool own_streams = false;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < mod->body_count; i++) {
            MirBody *body = mod->bodies[i];
            for (uint32_t b = 0; b < body->block_count; b++) {
                for (int s = 0; s < body->blocks[b].stmt_count; s++) {
                    MirStmt *st = &body->blocks[b].stmts[s];
                    if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_CALL) continue;
                    MirRvalue *call = &st->assign.rhs;
                    if (call->call.is_indirect || !call->call.func_name) continue;
                    if (pass == 0) {
                        for (size_t k = 0; k < sizeof(makers) / sizeof(makers[0]); k++) {
                            if (strcmp(call->call.func_name, makers[k]) == 0) own_streams = true;
                        }
                    } else {
                        call->call.calls_back = is_callback_call(call->call.func_name, own_streams);
                    }
                }
            }
        }
    }
}

MirModule *mir_lower_hir(const HirModule *hir, Arena *mir_arena,
                         StringInterner *interner, DiagEngine *diag) {
    (void)diag;
    MirModule *mod = ARENA_NEW(mir_arena, MirModule);
    mod->globals = hir->globals;
    mod->global_count = hir->global_count;
    mod->aliases = hir->aliases;
    mod->alias_count = hir->alias_count;
    mod->body_count = hir->function_count;
    if (hir->function_count > 0) {
        mod->bodies = ARENA_ARRAY(mir_arena, MirBody *, (size_t)hir->function_count);
    }

    for (int i = 0; i < hir->function_count; i++) {
        const HirFunction *fn = hir->functions[i];
        MirBody *body = ARENA_NEW(mir_arena, MirBody);
        body->name = fn->name;
        body->link_name = fn->link_name ? fn->link_name : fn->name;
        body->is_static = fn->is_static;
        body->return_type = fn->return_type;
        body->param_count = fn->param_count;
        body->is_variadic = fn->is_variadic;
        body->is_noreturn = fn->is_noreturn;
        body->has_volatile = fn->has_volatile;
        body->is_constructor = fn->is_constructor;
        body->is_weak = fn->is_weak;
        body->section = fn->section;
        body->is_destructor = fn->is_destructor;
        body->ctor_priority = fn->ctor_priority;
        body->dtor_priority = fn->dtor_priority;
        body->span = fn->span;

        uint32_t init_locals = fn->local_count + 16;
        body->locals = ARENA_ARRAY(mir_arena, MirLocalDecl, init_locals);
        body->local_count = fn->local_count;
        body->local_cap = init_locals;

        for (int p = 0; p < fn->param_count; p++) {
            MirLocalId pid = fn->params[p].local_id;
            body->locals[pid] = (MirLocalDecl){
                .name = fn->params[p].name,
                .type = fn->params[p].type,
                .is_param = true,
                .is_temp = false,
                .span = fn->span
            };
        }

        body->block_cap = 16;
        body->blocks = ARENA_ARRAY(mir_arena, MirBasicBlock, 16);

        MirBuilder builder = {
            .arena = mir_arena,
            .interner = interner,
            .body = body,
            .current_bb = 0,
            .ctrl_top = -1,
            .fn = fn
        };
        MirBlockId entry = mir_new_block(&builder);
        builder.current_bb = entry;

        if (fn->body) {
            lower_stmt(&builder, fn->body);
            if (!mir_block_terminated(&builder, builder.current_bb)) {
                mir_terminate(&builder, (MirTerminator){
                    .kind = MIR_TERM_RETURN,
                    .span = fn->span,
                    .has_return_val = false
                });
            }
        }

        finish_computed_gotos(&builder);
        finish_gotos(&builder);
        body->label_addr_count = fn->label_addr_count;
        body->label_syms = fn->label_syms;
        body->label_blocks = ARENA_ARRAY(mir_arena, MirBlockId, (size_t)fn->label_addr_count + 1);
        for (int l = 0; l < fn->label_addr_count; l++) {
            body->label_blocks[l] = find_jump_label(&builder, fn->label_addrs[l])->bb;
        }
        for (uint32_t l = 0; l < body->local_count; l++) {
            if (body->locals[l].type) continue;   // Of code that is never evaluated, as in `sizeof`
            HirType *unused = ARENA_NEW(mir_arena, HirType);
            unused->kind = HIR_TY_INT;
            unused->size = unused->align = 4;
            body->locals[l].type = unused;
            body->locals[l].name = "(unused)";
        }

        mod->bodies[i] = body;
    }

    mark_callbacks(mod);
    return mod;
}

// ============================================================================
// 3. OWNERSHIP SLOTS (Whole Locals Plus the Pointer Fields of Struct Locals)
// ============================================================================
//
// Both the safety checker and drop elaboration track state per *slot*. Slot `l`
// for `l < local_count` is the local itself; after those come one slot per
// pointer-typed field of every struct local (nested structs flattened), so
// `s.buf = malloc(n)` is owned by `s.buf` exactly like a pointer local would be.

#define NO_SLOT UINT32_MAX

typedef struct {
    uint32_t n_locals;
    uint32_t n_slots;
    uint32_t cap;
    HirField *field;      // Field slots: the pointer field, offset from the start of the local
    char **name;          // Field slots: "s.inner.buf"; NULL for whole-local slots
    uint32_t *first;      // Per local: its first field slot
    uint32_t *count;      // Per local: how many field slots it has
} SlotTable;

// Union members share their memory, so a pointer in one is not tracked: like a
// pointer stored through another pointer, it belongs to code the checker cannot see.
static void slot_table_add_fields(SlotTable *t, const HirType *ty, size_t base, const char *prefix) {
    if (!ty || ty->kind != HIR_TY_STRUCT || !ty->struct_def || ty->struct_def->is_union) return;
    const HirStructDef *def = ty->struct_def;
    for (int i = 0; i < def->field_count; i++) {
        const HirField *f = &def->fields[i];
        const char *name = f->name ? f->name : "";   // An anonymous member adds no name
        size_t len = strlen(prefix) + strlen(name) + 2;
        char *path = xmalloc(len);
        snprintf(path, len, "%s%s%s", prefix, f->name ? "." : "", name);
        if (f->type && f->type->kind == HIR_TY_POINTER) {
            if (t->n_slots == t->cap) {
                t->cap *= 2;
                t->field = xrealloc(t->field, sizeof(HirField) * t->cap);
                t->name = xrealloc(t->name, sizeof(char *) * t->cap);
            }
            uint32_t s = t->n_slots++;
            t->field[s] = *f;
            t->field[s].offset = base + f->offset;
            t->name[s] = path;
        } else {
            slot_table_add_fields(t, f->type, base + f->offset, path);
            free(path);
        }
    }
}

static SlotTable slot_table_build(const MirBody *body) {
    SlotTable t = {0};
    t.n_locals = body->local_count;
    t.n_slots = t.n_locals;
    t.cap = t.n_locals + 8;
    t.field = xcalloc(t.cap, sizeof(HirField));
    t.name = xcalloc(t.cap, sizeof(char *));
    t.first = xcalloc(t.n_locals ? t.n_locals : 1, sizeof(uint32_t));
    t.count = xcalloc(t.n_locals ? t.n_locals : 1, sizeof(uint32_t));
    for (uint32_t l = 0; l < t.n_locals; l++) {
        t.first[l] = t.n_slots;
        slot_table_add_fields(&t, body->locals[l].type, 0, body->locals[l].name);
        t.count[l] = t.n_slots - t.first[l];
    }
    return t;
}

static void slot_table_free(SlotTable *t) {
    for (uint32_t s = t->n_locals; s < t->n_slots; s++) free(t->name[s]);
    free(t->field);
    free(t->name);
    free(t->first);
    free(t->count);
}

static const char *slot_name(const MirBody *body, const SlotTable *t, uint32_t s) {
    return s < t->n_locals ? body->locals[s].name : t->name[s];
}

static HirType *mir_place_type(const MirBody *body, MirPlace place) {
    if (place.field) return place.field->type;
    HirType *base = body->locals[place.local].type;
    if (place.deref) return base && base->kind == HIR_TY_POINTER ? base->pointee : NULL;
    return base;
}

// The slot a place names: a whole local, or a pointer field of a struct local.
// Places behind a pointer (`*p`, `p->f`) belong to someone else: NO_SLOT.
static uint32_t slot_of_place(const SlotTable *t, MirPlace p) {
    if (p.deref || p.local >= t->n_locals) return NO_SLOT;
    if (!p.field) return p.local;
    if (!p.field->type || p.field->type->kind != HIR_TY_POINTER) return NO_SLOT;
    for (uint32_t i = 0; i < t->count[p.local]; i++) {
        uint32_t s = t->first[p.local] + i;
        if (t->field[s].offset == p.field->offset) return s;
    }
    return NO_SLOT;
}

// The field slots inside a struct-typed place, as the range [*lo, *hi)
static bool place_field_slots(const SlotTable *t, MirPlace p, const HirType *ty,
                              uint32_t *lo, uint32_t *hi) {
    if (p.deref || p.local >= t->n_locals || !ty || ty->kind != HIR_TY_STRUCT) return false;
    size_t base = p.field ? p.field->offset : 0;
    *lo = *hi = t->first[p.local];
    for (uint32_t i = 0; i < t->count[p.local]; i++) {
        uint32_t s = t->first[p.local] + i;
        size_t off = t->field[s].offset;
        if (off < base) { *lo = *hi = s + 1; continue; }
        if (off >= base + ty->size) break;
        *hi = s + 1;
    }
    return true;
}

// ============================================================================
// 4. RUST-STYLE DATAFLOW BORROW & SAFETY CHECKER
// ============================================================================

typedef enum {
    STATE_BOTTOM = 0,   // Unreachable path
    STATE_UNINIT,       // Declared, never initialized
    STATE_INIT,         // Valid initialized value
    STATE_MAYBE_UNINIT, // Initialized on some paths, uninitialized on others
    STATE_MOVED,        // Ownership transferred to another variable or function
    STATE_MAYBE_MOVED,  // Moved on some paths, live on others
    STATE_FREED,        // Explicitly passed to free()
    STATE_MAYBE_FREED,  // Freed on some paths, live on others
    STATE_DANGLING,     // Borrows a stack local whose scope has ended
    STATE_MAYBE_DANGLING
} LocalState;

typedef enum {
    PROV_UNKNOWN = 0,
    PROV_LOCAL_STACK,   // Points to a local stack variable (`&x`)!
    PROV_HEAP,          // Returned by `malloc()`
    PROV_LOCAL_LOAN,    // Computed from a pointer to a local; the borrow checker follows it
    PROV_HEAP_BORROW    // Computed from an owned heap pointer (`p + 1`, `strchr(p, 'x')`)
} PtrProvenance;

typedef enum {
    NULL_NONNULL = 0,   // Not known to be null: non-allocation results, parameters, checked pointers
    NULL_MAYBE,         // Allocation result (`malloc` returns null on failure), or null on some paths
    NULL_IS             // Assigned `0`, or on the null branch of a null test
} Nullness;

#define NULL_PTR_BITS 22

typedef struct {
    LocalState state;
    PtrProvenance prov;
    MirLocalId target_local; // If prov is PROV_LOCAL_STACK or PROV_LOCAL_LOAN, which local it borrows
    // If prov == PROV_HEAP_BORROW: the slot that owns the memory
    Nullness null;
    uint32_t null_src;       // Named slot the possibly-null value came from (for temps)
    // If prov == PROV_LOCAL_STACK: it points into an array, so pointers computed from it do
    // too. Other pointers to locals are followed by the borrow checker, as loans. (No implicit
    // padding here: the struct is compared with memcmp.)
    uint32_t in_array : 1;
    uint32_t may_own : 1;    // It owned memory on one of the paths that lead here
    uint32_t is_checked : 1; // It is not null for certain, after a null check
    // It owns memory as a parameter that the function may free. Copying it to another local
    // does not move it: the copy is another name for it, `is_alias` and PROV_HEAP_BORROW of it,
    // and freeing or moving the copy frees or moves the parameter.
    uint32_t param_owned : 1;
    uint32_t is_alias : 1;
    uint32_t held_dead : 2;  // HELD_*: whether the local in `held` went out of scope
    // NOT_ALLOC_*: it points into memory that `malloc` did not give, on every path that leads
    // here: a local, a global, a function or a string literal, so `free` must not get it
    uint32_t not_alloc : 3;
    uint32_t null_ptr : NULL_PTR_BITS;  // 1 + the entry of `global_ptrs` it was read from, or 0
    uint32_t move_span;      // Where ownership was moved: an id of the SpanTable, or 0
    uint32_t null_span;      // Where the value may have become null: the same
    // 1 + a local whose address was stored in the memory this slot owns, or in the local array
    // it is (`h->ip = &x`, `slots[0] = &x`), or 0. As in Rust, where a `Box<Holder<'a>>` lives
    // no longer than `'a`, the pointers read from there must not outlive the local.
    uint32_t held;
    uint32_t not_alloc_span; // Where the address in `not_alloc` was taken: an id of the SpanTable, or 0
    const char *null_fn;     // Allocation function that produced it, or NULL
} SlotInfo;

enum { NOT_ALLOC_NO, NOT_ALLOC_LOCAL, NOT_ALLOC_GLOBAL, NOT_ALLOC_FUNCTION, NOT_ALLOC_STRING, NOT_ALLOC_MIXED };
_Static_assert(sizeof(SlotInfo) == 48, "SlotInfo is copied and compared constantly: keep it small");

enum { HELD_LIVE, HELD_DEAD, HELD_MAYBE_DEAD };

// Which parameters the result of a function may point into: `char *skip(char *s)` returns
// `s` or a pointer computed from it. Only functions with a body in one of the files checked
// together have one.
typedef struct {
    const MirBody *body;
    int module;              // The file it is in: its index among the files checked together
    uint64_t params;         // Bit i: parameter i
    // For ownership, on the safe side: `kept` parameters may be freed or stored somewhere,
    // and `returned` ones may be in the result, also through functions we know nothing about
    uint64_t kept, returned;
    uint64_t numbered;   // Turned into numbers that may become pointers again, see becomes_number
    uint64_t written;    // What these point to may be changed through them
    uint64_t freed;      // These may be freed, see ArgUse
    uint64_t reached;    // The result may point into these, or into what they lead to
    bool is_loaded;      // The result may be a pointer read from memory
    bool may_free;       // It may free memory, or call a function that does
    bool allocates;      // It returns new memory, see find_allocators
    bool nonnull;        // An allocator whose result is never null, see find_allocator_nulls
    bool nonzero;        // It returns an integer, never 0 if the parameters in `nonzero_if` are not
    uint64_t nonzero_if;
} ResultFlow;

// A pointer in a global variable, `offset` bytes from its start
typedef struct GlobalPtr {
    InternedStr symbol;
    size_t offset;
    const HirGlobal *global;
    const HirField *field;   // NULL: the variable itself
    bool in_union;           // Shares memory with something else, so checks do not last
    uint32_t id;             // Its number in GlobalFacts, or NO_GLOBAL
} GlobalPtr;

#define NO_GLOBAL UINT32_MAX

// The functions of all the files checked together, as seen from one of them, `module`: its
// own functions, and those of the others that are not `static`. Every file has one, and they
// share `items`.
typedef struct ResultFlows {
    ResultFlow *items;
    int count;
    int module;
    bool ints_become_pointers;   // Some file casts integers to pointers somewhere
} ResultFlows;

// The pointers in global variables that are never null, see find_never_null
typedef struct {
    int *first;       // Per global: the number of its first pointer; one more at the end
    size_t *offset;   // Per pointer: where it is in the global
    bool *is_set;     // Per pointer: it is never null, as far as is known
} NeverNull;

// What the functions of the file do to the global pointers they read, see find_global_facts.
// Those pointers have numbers, by which sets of them are bit sets of `words` words each.
typedef struct {
    uint32_t count, words;
    InternedStr *symbol;   // Per pointer, sorted by symbol and then offset
    size_t *offset;
    uint64_t *escaped;     // Code that is not in the file, or a pointer, may change them
    uint64_t *outside;     // A call to code that is not in the file, or through a pointer, may
                           // set these to null
    uint64_t *entry;       // Per body: not null whenever it is called
    uint64_t *may_null;    // Per body: calling it may set these to null
    uint64_t *exit;        // Per body: not null whenever it returns
    InternedStr *names;    // The bodies that calls by name reach, sorted
    int *name_body;
    int n_names;
    bool *is_root;         // Per body: it may run first, or be called from outside the file
    InternedStr *quiet;    // Called functions outside the file that call none of its code, sorted
    int n_quiet;
} GlobalFacts;

// What one body does, for find_global_facts
typedef struct {
    uint64_t *stores;   // The global pointers it sets to values that may be null
    uint64_t *entry;    // Per body: whether each pointer is not null at every call of it here
    uint64_t *exit;     // Whether each is not null at every return
} GlobalSummary;

static inline bool bit_get(const uint64_t *set, uint32_t i) {
    return set[i >> 6] >> (i & 63) & 1;
}

static inline void bit_set(uint64_t *set, uint32_t i) {
    set[i >> 6] |= (uint64_t)1 << (i & 63);
}

// The number of the pointer at `offset` in global `symbol`, or NO_GLOBAL
static uint32_t facts_find(const GlobalFacts *f, InternedStr symbol, size_t offset) {
    uint32_t lo = 0, hi = f->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if ((uintptr_t)f->symbol[mid] < (uintptr_t)symbol ||
            (f->symbol[mid] == symbol && f->offset[mid] < offset)) lo = mid + 1;
        else hi = mid;
    }
    return lo < f->count && f->symbol[lo] == symbol && f->offset[lo] == offset ? lo : NO_GLOBAL;
}

// The first number of global `symbol`'s pointers, or `count`
static uint32_t facts_first(const GlobalFacts *f, InternedStr symbol) {
    uint32_t lo = 0, hi = f->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if ((uintptr_t)f->symbol[mid] < (uintptr_t)symbol) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static bool facts_has_name(const InternedStr *names, int n, InternedStr name) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((uintptr_t)names[mid] < (uintptr_t)name) lo = mid + 1;
        else hi = mid;
    }
    return lo < n && names[lo] == name;
}

// The body that a call by name in this file reaches, or -1
static int facts_callee(const GlobalFacts *f, const MirRvalue *call) {
    if (call->call.is_indirect) return -1;
    int lo = 0, hi = f->n_names;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((uintptr_t)f->names[mid] < (uintptr_t)call->call.func_name) lo = mid + 1;
        else hi = mid;
    }
    return lo < f->n_names && f->names[lo] == call->call.func_name ? f->name_body[lo] : -1;
}

// The spans that SlotInfo names, by number, so that it stays small: a function's dataflow
// keeps one per slot and block. Number 0 is no span; equal spans get one number, so
// SlotInfo can still be compared with memcmp.
typedef struct {
    Span *spans;          // By number; [0] unused
    uint32_t count, cap;
    uint32_t *slots;      // Open addressing: a number, or 0 for an empty slot
    uint32_t n_slots;     // A power of 2
} SpanTable;

static bool same_span(const Span *a, const Span *b) {
    return a->start == b->start && a->file == b->file && a->length == b->length && a->line == b->line &&
           a->expanded_from_start == b->expanded_from_start && a->expanded_from_file == b->expanded_from_file &&
           a->expanded_from_length == b->expanded_from_length && a->expanded_from_line == b->expanded_from_line;
}

static uint32_t hash_span(const Span *sp) {
    uint64_t h = (uint64_t)(uintptr_t)sp->start * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t)(uintptr_t)sp->expanded_from_start + (uint64_t)(unsigned)sp->line * 0x100000001B3ull;
    h ^= h >> 29;
    return (uint32_t)(h * 0xBF58476D1CE4E5B9ull >> 32);
}

static uint32_t span_id(SpanTable *t, Span sp) {
    if (!t || !sp.file) return 0;
    if (2 * (t->count + 1) >= t->n_slots) {   // Grow, at most half full
        uint32_t n = t->n_slots ? 2 * t->n_slots : 256;
        uint32_t *slots = xcalloc(n, sizeof(uint32_t));
        for (uint32_t id = 1; id < t->count + 1 && t->count; id++) {
            uint32_t k = hash_span(&t->spans[id]) & (n - 1);
            while (slots[k]) k = (k + 1) & (n - 1);
            slots[k] = id;
        }
        free(t->slots);
        t->slots = slots;
        t->n_slots = n;
    }
    uint32_t k = hash_span(&sp) & (t->n_slots - 1);
    for (; t->slots[k]; k = (k + 1) & (t->n_slots - 1)) {
        if (same_span(&t->spans[t->slots[k]], &sp)) return t->slots[k];
    }
    if (t->count + 2 > t->cap) {
        t->cap = t->cap ? 2 * t->cap : 256;
        t->spans = xrealloc(t->spans, t->cap * sizeof(Span));
    }
    uint32_t id = ++t->count;
    t->spans[id] = sp;
    t->slots[k] = id;
    return id;
}

static Span span_at(const SpanTable *t, uint32_t id) {
    return t && id ? t->spans[id] : (Span){0};
}

typedef struct {
    const MirBody *body;
    const SlotTable *t;
    DiagEngine *diag;
    const ResultFlows *flows;
    const HirGlobal *globals;
    int global_count;
    bool *reported;          // Per slot, and per entry of `global_ptrs`: report each slot's first error only
    const NeverNull *never_null;
    // The global pointers that `body` reads. Slot `t->n_slots + k` only tells whether number
    // `k` is known not to be null right now.
    const struct GlobalPtr *global_ptrs;
    uint32_t n_global_ptrs;
    const bool *is_exposed;  // Per slot: the address of its variable is taken
    bool *null_reported;     // Per slot: a null error has named it
    bool emit_errors;
    const bool *never_negative;   // Per local: an integer that only counts up from 0, or NULL
    const struct NonZero *nonzero;   // Per local, see find_nonzero_locals; or NULL
    SpanTable *spans;        // Of the spans that SlotInfo names; NULL where they are not needed
    const GlobalFacts *facts;     // Or NULL: nothing is known about other functions
    int body_index;               // Of `body` in the module
    bool *escaped_globals;   // Set: per global, its address is passed on (not never_null)
} CheckCtx;

static SlotInfo join_slot(SlotInfo a, SlotInfo b) {
    if (a.state == STATE_BOTTOM) return b;
    if (b.state == STATE_BOTTOM) return a;

    SlotInfo out = a;
    if (!a.move_span && b.move_span) {
        out.move_span = b.move_span;
    }

    if (a.state != b.state) {
        if (a.state == STATE_FREED || b.state == STATE_FREED ||
            a.state == STATE_MAYBE_FREED || b.state == STATE_MAYBE_FREED) {
            out.state = STATE_MAYBE_FREED;
        } else if (a.state == STATE_DANGLING || b.state == STATE_DANGLING ||
                   a.state == STATE_MAYBE_DANGLING || b.state == STATE_MAYBE_DANGLING) {
            out.state = STATE_MAYBE_DANGLING;
        } else if (a.state == STATE_MOVED || b.state == STATE_MOVED ||
                   a.state == STATE_MAYBE_MOVED || b.state == STATE_MAYBE_MOVED) {
            out.state = STATE_MAYBE_MOVED;
        } else {
            out.state = STATE_MAYBE_UNINIT;
        }
    }
    out.is_checked = a.is_checked && b.is_checked;
    if (!b.not_alloc) out.not_alloc = out.not_alloc_span = 0;
    else if (a.not_alloc && b.not_alloc != a.not_alloc) out.not_alloc = NOT_ALLOC_MIXED;
    out.may_own = a.may_own || b.may_own || a.prov == PROV_HEAP || b.prov == PROV_HEAP;
    out.param_owned = a.param_owned || b.param_owned;
    if (a.prov == b.prov) out.is_alias = a.is_alias && b.is_alias && a.target_local == b.target_local;
    if (!a.held) {
        out.held = b.held;
        out.held_dead = b.held_dead;
    } else if (b.held == a.held && b.held_dead != a.held_dead) {
        out.held_dead = HELD_MAYBE_DEAD;
    } else if (b.held && b.held != a.held && a.held_dead == HELD_LIVE) {
        out.held = b.held;   // Keep one that may have died, if either
        out.held_dead = b.held_dead;
    }
    if (a.prov != b.prov) {
        // Keep the one that can dangle, if any
        static const PtrProvenance order[] = { PROV_LOCAL_STACK, PROV_LOCAL_LOAN, PROV_HEAP_BORROW };
        out.prov = PROV_UNKNOWN;
        for (int i = 0; i < 3 && out.prov == PROV_UNKNOWN; i++) {
            if (a.prov != order[i] && b.prov != order[i]) continue;
            const SlotInfo *from = b.prov == order[i] ? &b : &a;
            out.prov = order[i];
            out.target_local = from->target_local;
            out.in_array = from->in_array;
            out.is_alias = from->is_alias;
        }
        // Null on one path and owning memory on the other: it owns whatever there is
        if ((a.prov == PROV_HEAP && b.prov == PROV_UNKNOWN && b.null == NULL_IS && b.state == STATE_INIT) ||
            (b.prov == PROV_HEAP && a.prov == PROV_UNKNOWN && a.null == NULL_IS && a.state == STATE_INIT)) {
            out.prov = PROV_HEAP;
        }
    }
    if (a.null != b.null) {
        // Keep the origin of whichever side may be null
        const SlotInfo *why = (a.null != NULL_NONNULL) ? &a : &b;
        out.null = NULL_MAYBE;
        out.null_src = why->null_src;
        out.null_span = why->null_span;
        out.null_fn = why->null_fn;
        out.null_ptr = why->null_ptr;
    }
    return out;
}

// Dereferencing a pointer that is null, or may be: `malloc()` and friends return null
// on failure, so like Rust's `Option<Box<T>>` the result must be checked before use.

static void report_null_deref(const CheckCtx *cx, const SlotInfo *info, uint32_t id, bool is_call, Span span) {
    // A temp (`p[i]` lowers to `_t = p + i; *_t`) is reported under the variable it came from
    uint32_t named = id;
    if (id < cx->t->n_locals && cx->body->locals[id].is_temp && info->null_src < cx->t->n_slots) {
        named = info->null_src;
    }
    const char *name = slot_name(cx->body, cx->t, named);
    char msg[256], label[160], note[256], note_label[400], global_name[96] = "", path[64] = "";
    if (info->null_ptr) {
        const HirGlobal *g = cx->global_ptrs[info->null_ptr - 1].global;
        const HirField *f = cx->global_ptrs[info->null_ptr - 1].field;
        if (f && !mir_field_path(g->type, f->offset, f->type, path, sizeof(path))) {
            snprintf(path, sizeof(path), ".%s", f->name ? f->name : "");
        }
        snprintf(global_name, sizeof(global_name), "%.31s%s", g->name, path);
        if (named < cx->t->n_locals && cx->body->locals[named].is_temp) {   // `*g` straight through the global
            name = global_name;
            bool *reported = &cx->reported[cx->t->n_slots + info->null_ptr - 1];
            if (*reported) return;
            *reported = true;
        }
    }
    if (named < cx->t->n_locals && !cx->body->locals[named].is_temp) {
        if (cx->null_reported[named]) return;
        cx->null_reported[named] = true;
    }
    if (info->null == NULL_IS) {
        snprintf(msg, sizeof(msg), is_call ? "call through null function pointer `%s`"
                                           : "dereference of null pointer `%s`", name);
        snprintf(label, sizeof(label), "`%s` is null here", name);
    } else {
        snprintf(msg, sizeof(msg), is_call ? "call through `%s`, which may be null"
                                           : "dereference of `%s`, which may be null", name);
        snprintf(label, sizeof(label), "`%s` is not checked for null before this use", name);
    }
    diag_emit(cx->diag, DIAG_ERROR, span, msg, label);

    if (!info->null_span) return;
    if (info->null_ptr) {
        const HirGlobal *g = cx->global_ptrs[info->null_ptr - 1].global;
        snprintf(note, sizeof(note), "%s pointer `%s` is null until it is set, and any function may reset it",
                 g->link_name == g->name ? "global" : "static", global_name);
        snprintf(note_label, sizeof(note_label),
                 "read here: check it first. A check lasts until a call or a store that may change it");
    } else if (info->null_fn) {
        snprintf(note, sizeof(note), "`%s()` returns null when the allocation fails", info->null_fn);
        snprintf(note_label, sizeof(note_label),
                 "`%s` may be null from here: check it with `if (%s)` or `if (!%s) return ...;`",
                 name, name, name);
    } else if (info->null == NULL_IS) {
        snprintf(note, sizeof(note), "`%s` is null because of this", name);
        snprintf(note_label, sizeof(note_label), "set to null or tested as null here");
    } else {
        snprintf(note, sizeof(note), "`%s` is null on some paths that reach the %s", name,
                 is_call ? "call" : "dereference");
        snprintf(note_label, sizeof(note_label), "may become null here");
    }
    diag_emit(cx->diag, DIAG_NOTE, span_at(cx->spans, info->null_span), note, note_label);
}

typedef enum { READ_VALUE, READ_DEREF, READ_CALL } ReadKind;

static void check_slot_read(const CheckCtx *cx, const SlotInfo *slots, uint32_t id,
                            ReadKind how, Span span) {
    if (!cx->emit_errors || id == NO_SLOT || cx->reported[id]) return;
    bool deref = how != READ_VALUE;

    SlotInfo info = slots[id];
    const char *name = slot_name(cx->body, cx->t, id);
    DiagEngine *diag = cx->diag;

    if (info.state == STATE_UNINIT || info.state == STATE_MAYBE_UNINIT) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 info.state == STATE_UNINIT
                     ? "use of possibly-uninitialized variable `%s`"
                     : "use of variable `%s` which is uninitialized on some control-flow paths",
                 name);
        diag_emit(diag, DIAG_ERROR, span, msg, "used here before initialization");
        cx->reported[id] = true;
    } else if (info.state == STATE_MOVED || info.state == STATE_MAYBE_MOVED) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 info.state == STATE_MOVED
                     ? "use of moved pointer `%s`"
                     : "use of pointer `%s` which may have been moved on another branch",
                 name);
        diag_emit(diag, DIAG_ERROR, span, msg,
                  deref ? "dereferenced after move" : "value used here after move");
        if (info.move_span) {
            diag_emit(diag, DIAG_NOTE, span_at(cx->spans, info.move_span),
                      "value moved here", "ownership transferred here");
        }
        cx->reported[id] = true;
    } else if (info.state == STATE_FREED || info.state == STATE_MAYBE_FREED) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 info.state == STATE_FREED
                     ? "use of freed pointer `%s` (use-after-free)"
                     : "use of pointer `%s` which may already be freed on another branch",
                 name);
        diag_emit(diag, DIAG_ERROR, span, msg,
                  deref ? "dereferenced after `free()`" : "read after `free()`");
        cx->reported[id] = true;
    } else if (info.state == STATE_DANGLING || info.state == STATE_MAYBE_DANGLING) {
        char msg[256], label[160];
        const char *target = slot_name(cx->body, cx->t, info.target_local);
        snprintf(msg, sizeof(msg),
                 info.state == STATE_DANGLING
                     ? "use of dangling pointer `%s`: `%s` is no longer in scope"
                     : "use of pointer `%s` which may dangle: `%s` is out of scope on some paths",
                 name, target);
        snprintf(label, sizeof(label), "%s after `%s` went out of scope",
                 deref ? "dereferenced" : "read", target);
        diag_emit(diag, DIAG_ERROR, span, msg, label);
        cx->reported[id] = true;
    } else if (deref && info.state != STATE_BOTTOM && info.null != NULL_NONNULL) {
        report_null_deref(cx, &info, id, how == READ_CALL, span);
        cx->reported[id] = true;
    }
}

// Reading a place reads its slot (the base pointer for `*p` / `p->f`), and reading a
// whole struct reads every pointer field inside it.
static void check_place_read(const CheckCtx *cx, const SlotInfo *slots, MirPlace place,
                             const HirType *ty, Span span) {
    uint32_t s = slot_of_place(cx->t, place);
    check_slot_read(cx, slots, s != NO_SLOT ? s : place.local, place.deref ? READ_DEREF : READ_VALUE, span);
    uint32_t lo, hi;
    if (place_field_slots(cx->t, place, ty, &lo, &hi)) {
        for (uint32_t f = lo; f < hi; f++) check_slot_read(cx, slots, f, READ_VALUE, span);
    }
}

// Whether argument `a` of `call`, an atomic built-in, is a pointer it reads or writes through
static bool atomic_derefs_arg(const MirRvalue *call, int a) {
    switch (call->call.atomic_op) {
        case ATOMIC_NONE: case ATOMIC_FENCE: case ATOMIC_SIGNAL_FENCE: return false;
        case ATOMIC_LOAD: case ATOMIC_STORE: return a <= 1;
        case ATOMIC_EXCHANGE: case ATOMIC_CMPXCHG: return a <= 2;
        case ATOMIC_CMPXCHG_N: return a <= 1;
        default: return a == 0;
    }
}

static void check_operand_read(const CheckCtx *cx, const SlotInfo *slots, MirOperand op, Span span) {
    if (op.kind == MIR_OP_COPY) check_place_read(cx, slots, op.place, op.type, span);
}

static bool is_moved(LocalState state) {
    return state == STATE_MOVED || state == STATE_MAYBE_MOVED;
}

// The memory that slot `owner` owned has another owner now, or was freed (`is_freed`)
static void release_borrows(const CheckCtx *cx, SlotInfo *slots, uint32_t owner, bool is_freed) {
    for (uint32_t s = 0; s < cx->t->n_slots; s++) {
        if (slots[s].prov != PROV_HEAP_BORROW || slots[s].target_local != owner) continue;
        if (is_freed && is_moved(slots[s].state)) {
            slots[s].target_local = NO_SLOT;   // See slot_give_to
            continue;
        }
        slots[s].prov = PROV_UNKNOWN;
        if (is_freed && slots[s].state == STATE_INIT) slots[s].state = STATE_FREED;
    }
}

// Slot `to` takes over the memory of slot `from`, and with it the pointers computed from it
static void hand_over_borrows(const CheckCtx *cx, SlotInfo *slots, uint32_t from, uint32_t to) {
    release_borrows(cx, slots, to, false);   // Those of its previous memory
    for (uint32_t s = 0; s < cx->t->n_slots; s++) {
        if (slots[s].prov == PROV_HEAP_BORROW && slots[s].target_local == from) slots[s].target_local = to;
    }
}

// The owner that alias `s` is another name for, else `s`
static uint32_t alias_owner(const CheckCtx *cx, const SlotInfo *slots, uint32_t s) {
    if (s == NO_SLOT || !slots[s].is_alias || slots[s].prov != PROV_HEAP_BORROW) return s;
    uint32_t owner = slots[s].target_local;
    return owner < cx->t->n_slots && slots[owner].prov == PROV_HEAP ? owner : s;
}

static void slot_move_out(const CheckCtx *cx, SlotInfo *slots, uint32_t s, Span span) {
    s = alias_owner(cx, slots, s);
    if (s != NO_SLOT && slots[s].prov == PROV_HEAP && slots[s].param_owned) {
        // Its other names are moved with it
        for (uint32_t a = 0; a < cx->t->n_slots; a++) {
            if (!slots[a].is_alias || slots[a].prov != PROV_HEAP_BORROW || slots[a].target_local != s) continue;
            slots[a] = (SlotInfo){ .state = STATE_MOVED, .move_span = span_id(cx->spans, span) };
        }
    }
    if (s != NO_SLOT && slots[s].prov == PROV_HEAP) {
        release_borrows(cx, slots, s, false);
        slots[s].state = STATE_MOVED;
        slots[s].prov = PROV_UNKNOWN;
        slots[s].may_own = 0;
        slots[s].move_span = span_id(cx->spans, span);
    }
}

// Moves the heap pointer in slot `from` to slot `to`. While it has a new owner in this
// function, or after that one freed it, `from` stays marked as PROV_HEAP_BORROW.
static void slot_give_to(const CheckCtx *cx, SlotInfo *slots, uint32_t from, uint32_t to, Span span) {
    hand_over_borrows(cx, slots, from, to);
    slot_move_out(cx, slots, from, span);
    slots[from].prov = PROV_HEAP_BORROW;
    slots[from].target_local = to;
}

// Whether `lhs` is in the memory that `value` owns: `p->next = p`, or through a pointer
// computed from `p`
static bool stores_into_itself(const SlotTable *t, const SlotInfo *slots, MirPlace lhs, MirOperand value) {
    if (!lhs.deref || value.kind != MIR_OP_COPY) return false;
    uint32_t base = slot_of_place(t, (MirPlace){ .local = lhs.local });
    uint32_t owner = slot_of_place(t, value.place);
    if (base == NO_SLOT || owner == NO_SLOT || slots[owner].prov != PROV_HEAP) return false;
    return base == owner || (slots[base].prov == PROV_HEAP_BORROW && slots[base].target_local == owner);
}

// Moving a value out of `op`: a heap pointer, or every heap pointer field of a struct
static void check_move_operand(const CheckCtx *cx, SlotInfo *slots, MirOperand op, Span span) {
    if (op.kind != MIR_OP_COPY) return;
    slot_move_out(cx, slots, slot_of_place(cx->t, op.place), span);
    uint32_t lo, hi;
    if (place_field_slots(cx->t, op.place, op.type, &lo, &hi)) {
        for (uint32_t f = lo; f < hi; f++) slot_move_out(cx, slots, f, span);
    }
}

// `&x` lets code we cannot see free or replace the pointers in `x`: stop treating them as owned
// It may also store any pointer there (an out-parameter), so their nullness is unknown too.
static void escape_slot(const CheckCtx *cx, SlotInfo *slots, uint32_t s) {
    SlotInfo *si = &slots[s];
    if (si->prov == PROV_HEAP) {
        release_borrows(cx, slots, s, false);
        si->prov = PROV_UNKNOWN;
    }
    si->null = NULL_NONNULL;
    si->null_span = 0;
    si->null_fn = NULL;
    si->null_ptr = 0;
    si->null_src = 0;
}

static void check_escape_place(const CheckCtx *cx, SlotInfo *slots, MirPlace place) {
    uint32_t s = slot_of_place(cx->t, place);
    if (s != NO_SLOT) escape_slot(cx, slots, s);
    uint32_t lo, hi;
    if (place_field_slots(cx->t, place, mir_place_type(cx->body, place), &lo, &hi)) {
        for (uint32_t f = lo; f < hi; f++) escape_slot(cx, slots, f);
    }
}

static bool is_alloc_func(const char *name) {
    return strcmp(name, "malloc") == 0 || strcmp(name, "calloc") == 0 ||
           strcmp(name, "realloc") == 0;
}

static bool operand_mentions(MirOperand op, MirLocalId local) {
    return op.kind == MIR_OP_COPY && op.place.local == local;
}

static bool stmt_mentions(const MirStmt *st, MirLocalId local) {
    const MirRvalue *rhs = &st->assign.rhs;
    if (st->assign.lhs.local == local) return true;
    switch (rhs->kind) {
        case MIR_RV_USE:    return operand_mentions(rhs->use, local);
        case MIR_RV_CAST:   return operand_mentions(rhs->cast_from, local);
        case MIR_RV_UNARY:  return operand_mentions(rhs->unary.operand, local);
        case MIR_RV_REF:    return rhs->ref_place.local == local;
        case MIR_RV_BINARY: return operand_mentions(rhs->binary.lhs, local) || operand_mentions(rhs->binary.rhs, local);
        case MIR_RV_VA_START:
        case MIR_RV_VA_ARG: return operand_mentions(rhs->va_ap, local);
        case MIR_RV_CALL:
            for (int a = 0; a < rhs->call.arg_count; a++) {
                if (operand_mentions(rhs->call.args[a], local)) return true;
            }
            return rhs->call.is_indirect && rhs->call.callee == local;
        default: return false;
    }
}

static bool is_null_const(MirOperand op) {
    return op.kind == MIR_OP_CONST_INT && op.int_val == 0;
}

static bool type_is_ptr_to_const(const HirType *t) {
    return t && t->kind == HIR_TY_POINTER && t->pointee && t->pointee->is_const;
}

static bool type_is_pointer(const HirType *ty) {
    return ty && ty->kind == HIR_TY_POINTER;
}

// Field slots are always pointer fields; a whole-local slot is a pointer if its local is
static bool slot_is_pointer(const MirBody *body, const SlotTable *t, uint32_t s) {
    return s >= t->n_locals || type_is_pointer(body->locals[s].type);
}

// Slot `s` was set to null
static void set_null(const CheckCtx *cx, SlotInfo *si, uint32_t s, Span span) {
    si->null = NULL_IS;
    si->null_span = span_id(cx->spans, span);
    si->null_fn = NULL;
    si->null_ptr = 0;
    si->null_src = s;
}

// The global of `globals` with this symbol, or NULL
static const HirGlobal *find_global_in(const HirGlobal *globals, int global_count, const char *symbol) {
    for (int i = 0; symbol && i < global_count; i++) {
        if (globals[i].link_name == symbol) return &globals[i];
    }
    return NULL;
}

static const HirGlobal *find_global(const CheckCtx *cx, const char *symbol) {
    return find_global_in(cx->globals, cx->global_count, symbol);
}

// Whether `op`, read from global variable `g`, is `const` and set by its initializer,
// as in `const struct Ops ops = { open_file };`. Such a pointer stays what it was set to.
static bool is_constant_pointer(const HirGlobal *g, MirOperand op) {
    if (!g->type->is_const && !op.type->is_const && !(op.place.field && op.place.field->type->is_const)) return false;
    size_t offset = op.place.field ? op.place.field->offset : 0;
    for (int k = 0; k < g->init_count; k++) {
        if (g->inits[k].offset == offset) return true;
    }
    return false;
}

// The slot for the pointer in global memory that `place` names, or NO_SLOT
static uint32_t find_global_ptr(const CheckCtx *cx, MirPlace place) {
    if (!place.deref || place.local >= cx->t->n_locals) return NO_SLOT;
    InternedStr symbol = cx->body->locals[place.local].global;
    size_t offset = place.field ? place.field->offset : 0;
    for (uint32_t k = 0; symbol && k < cx->n_global_ptrs; k++) {
        if (cx->global_ptrs[k].symbol == symbol && cx->global_ptrs[k].offset == offset) return cx->t->n_slots + k;
    }
    return NO_SLOT;
}

// The same, if a null check of the pointer lasts
static uint32_t global_ptr_slot(const CheckCtx *cx, MirPlace place) {
    uint32_t s = find_global_ptr(cx, place);
    return s != NO_SLOT && cx->global_ptrs[s - cx->t->n_slots].in_union ? NO_SLOT : s;
}

// A pointer read out of a global variable may be null: globals start out zeroed, and any
// call may change them. A check of one lasts until something may have changed it.
static bool null_from_global(const CheckCtx *cx, const SlotInfo *slots, SlotInfo *fresh, MirOperand op, uint32_t src,
                             Span span) {
    if (op.kind != MIR_OP_COPY || !op.place.deref || op.place.local >= cx->t->n_locals) return false;
    if (!type_is_pointer(op.type)) return false;
    const HirGlobal *global = find_global(cx, cx->body->locals[op.place.local].global);
    if (!global || is_constant_pointer(global, op)) return false;
    size_t offset = op.place.field ? op.place.field->offset : 0;
    const NeverNull *never = cx->never_null;
    for (int k = never->first[global - cx->globals]; k < never->first[global - cx->globals + 1]; k++) {
        if (never->offset[k] == offset && never->is_set[k]) return false;
    }
    uint32_t ptr = find_global_ptr(cx, op.place);
    if (ptr == NO_SLOT || slots[ptr].null == NULL_NONNULL) return false;
    if (ptr - cx->t->n_slots + 1 >= (1u << NULL_PTR_BITS)) return false;   // Too many to name
    fresh->null = NULL_MAYBE;
    fresh->null_span = span_id(cx->spans, span);
    fresh->null_fn = NULL;
    fresh->null_ptr = ptr - cx->t->n_slots + 1;
    fresh->null_src = src;
    return true;
}

// Nullness of the value assigned to slot `dst` (`fresh` already holds what a plain copy carries)
static void null_transfer(const CheckCtx *cx, const SlotInfo *slots, SlotInfo *fresh,
                          uint32_t dst, const MirRvalue *rhs, Span span) {
    const SlotTable *t = cx->t;
    bool dst_named = dst >= t->n_locals || !cx->body->locals[dst].is_temp;
    const SlotInfo *from = NULL;  // Pointer value this one is derived from

    switch (rhs->kind) {
        case MIR_RV_USE:
            if (is_null_const(rhs->use) && slot_is_pointer(cx->body, t, dst)) {
                set_null(cx, fresh, dst, span);
                return;
            }
            if (null_from_global(cx, slots, fresh, rhs->use, dst_named ? dst : NO_SLOT, span)) return;
            // A copy already carries the source's nullness in `fresh`
            if (fresh->null != NULL_NONNULL && dst_named) fresh->null_src = dst;
            return;
        case MIR_RV_ZERO:
            if (slot_is_pointer(cx->body, t, dst)) set_null(cx, fresh, dst, span);
            return;
        case MIR_RV_CALL:
            if (is_alloc_func(rhs->call.func_name) || (rhs->call.allocates && !allocator_is_nonnull(cx->flows, rhs))) {
                fresh->null = NULL_MAYBE;
                fresh->null_span = span_id(cx->spans, span);
                fresh->null_fn = rhs->call.func_name;
                fresh->null_ptr = 0;
                fresh->null_src = dst;
            }
            return;
        case MIR_RV_BINARY:   // Pointer arithmetic / indexing: `p + i` is null-ish when `p` is
            if (null_from_global(cx, slots, fresh, rhs->binary.lhs, dst_named ? dst : NO_SLOT, span)) return;
            if (rhs->binary.lhs.kind == MIR_OP_COPY && type_is_pointer(rhs->binary.lhs.type)) {
                uint32_t s = slot_of_place(t, rhs->binary.lhs.place);
                if (s != NO_SLOT && !rhs->binary.lhs.place.deref) from = &slots[s];
            }
            break;
        case MIR_RV_CAST:
            if (null_from_global(cx, slots, fresh, rhs->cast_from, dst_named ? dst : NO_SLOT, span)) return;
            if (rhs->cast_from.kind == MIR_OP_COPY && type_is_pointer(rhs->cast_from.type)) {
                uint32_t s = slot_of_place(t, rhs->cast_from.place);
                if (s != NO_SLOT && !rhs->cast_from.place.deref) from = &slots[s];
            }
            break;
        default:
            return;
    }
    if (from && from->null != NULL_NONNULL) {
        fresh->null = from->null;
        fresh->null_span = from->null_span;
        fresh->null_fn = from->null_fn;
        fresh->null_ptr = from->null_ptr;
        fresh->null_src = dst_named ? dst : from->null_src;
    }
}

// libc functions that use the pointers they get, but neither free nor keep them. The result
// may point into argument `returned`, if that is not -1.
static const struct { const char *name; int returned; } borrowing_libc[] = {
    { "strcpy", 0 }, { "strncpy", 0 }, { "strcat", 0 }, { "strncat", 0 }, { "stpcpy", 0 },
    { "stpncpy", 0 }, { "strlcpy", -1 }, { "strlcat", -1 }, { "strxfrm", -1 },
    { "__asm__", -1 },   // Inline assembly: reads its inputs and writes its outputs, frees nothing
    { "memcpy", 0 }, { "memmove", 0 }, { "mempcpy", 0 }, { "memset", 0 }, { "memcmp", -1 },
    { "bzero", -1 }, { "explicit_bzero", -1 },
    { "strchr", 0 }, { "strrchr", 0 }, { "strchrnul", 0 }, { "strstr", 0 }, { "strcasestr", 0 },
    { "strpbrk", 0 }, { "strtok", 0 }, { "strtok_r", 0 }, { "memchr", 0 }, { "memrchr", 0 },
    { "rawmemchr", 0 }, { "memmem", 0 },
    { "strdup", -1 }, { "strndup", -1 }, { "getenv", -1 }, { "fopen", -1 },
    { "fgets", 0 }, { "fread", -1 }, { "read", -1 }, { "pread", -1 }, { "recv", -1 }, { "recvfrom", -1 },
    { "readlink", -1 }, { "getcwd", 0 }, { "realpath", 1 }, { "gethostname", -1 }, { "strerror_r", 1 },
    { "getrandom", -1 }, { "getentropy", -1 }, { "stat", -1 }, { "lstat", -1 }, { "fstat", -1 },
    { "sprintf", -1 }, { "snprintf", -1 }, { "vsprintf", -1 }, { "vsnprintf", -1 },
    { "qsort", -1 }, { "bsearch", 1 },
    { "time", -1 }, { "gettimeofday", -1 }, { "clock_gettime", -1 }, { "strftime", -1 },
    { "asctime_r", 1 }, { "ctime_r", 1 }, { "gmtime_r", 1 }, { "localtime_r", 1 },
    { "inet_ntop", 2 }, { "inet_pton", -1 }, { "mbstowcs", -1 }, { "wcstombs", -1 },
    { "frexp", -1 }, { "modf", -1 },
    // Handles and static data, which do not point into the names they are given
    { "opendir", -1 }, { "popen", -1 }, { "dlopen", -1 }, { "dlsym", -1 }, { "setlocale", -1 },
    { "getpwnam", -1 }, { "getgrnam", -1 }, { "gethostbyname", -1 }, { "ttyname", -1 },
    { "mkstemp", -1 }, { "mkdtemp", 0 },
};

static const ResultFlow *find_flow(const ResultFlows *flows, const MirRvalue *call) {
    const ResultFlow *other = NULL;   // One in another file, which the call may reach by linking
    for (int i = 0; i < flows->count && !call->call.is_indirect; i++) {
        const ResultFlow *flow = &flows->items[i];
        if (flow->body->name != call->call.func_name) continue;
        if (flow->module == flows->module) return flow;
        // A `weak` one may be replaced when linking, and one renamed by `__asm__` has another symbol
        const MirBody *body = flow->body;
        if (!other && !body->is_static && !body->is_weak && body->link_name == body->name) other = flow;
    }
    return other;
}

// Whether `call`, of an allocator, never returns null
static bool allocator_is_nonnull(const ResultFlows *flows, const MirRvalue *call) {
    const ResultFlow *flow = find_flow(flows, call);
    return flow && flow->nonnull;
}

// The index of the called function in `borrowing_libc`, or -1
static int find_borrowing_libc(const MirRvalue *call) {
    int count = call->call.is_indirect ? 0 : (int)(sizeof(borrowing_libc) / sizeof(borrowing_libc[0]));
    for (int i = 0; i < count; i++) {
        if (strcmp(borrowing_libc[i].name, call->call.func_name) == 0) return i;
    }
    return -1;
}

// Library functions that leave every global variable of the program alone, and free nothing
// that it uses. Those that write to memory may write to a global.
static bool is_quiet_libc(const MirRvalue *call) {
    if (call->call.calls_back) return false;
    static const char *const names[] = {
        "strlen", "strnlen", "strcmp", "strncmp", "strcasecmp", "strncasecmp", "strcoll", "strchr", "strrchr", "strstr",
        "strspn", "strcspn", "strpbrk", "memcmp", "memchr", "strdup", "strndup", "strerror", "getenv",
        "malloc", "calloc", "printf", "fprintf", "vprintf", "vfprintf", "puts", "fputs", "putchar", "fputc", "putc",
        "fwrite", "write", "fflush", "perror", "getchar", "fgetc", "getc", "ungetc", "feof", "ferror",
        "isalpha", "isdigit", "isalnum", "isspace", "isupper", "islower", "isprint", "ispunct", "iscntrl", "isxdigit",
        "toupper", "tolower", "__ctype_b_loc", "__ctype_tolower_loc", "__ctype_toupper_loc", "__errno_location",
        "abs", "labs", "atoi", "atol", "atof", "rand", "random", "isatty", "exit", "abort", "_Exit", "__assert_fail",
        "longjmp", "_longjmp", "siglongjmp",
    };
    if (call->call.is_indirect) return false;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(call->call.func_name, names[i]) == 0) return true;
    }
    return false;
}

// Library functions that call no code of the program, unless it is passed to them as a
// function pointer (`qsort(v, n, size, compare)`): they only change what their pointers point
// to. (`exit` runs `atexit` handlers, but does not come back.)
static bool calls_no_program_code(const MirRvalue *call) {
    if (call->call.calls_back) return false;
    static const char *const names[] = {
        "free", "realloc", "fclose", "fseek", "fseeko", "ftell", "ftello", "rewind", "fileno", "fdopen", "freopen",
        "setvbuf", "setbuf", "fgetpos", "fsetpos", "clearerr", "open", "close", "creat", "lseek", "unlink", "remove",
        "rename", "rmdir", "mkdir", "chdir", "chmod", "fchmod", "umask", "access", "dup", "dup2", "pipe", "readdir",
        "closedir", "rewinddir", "sscanf", "fscanf", "scanf", "vsscanf", "vfscanf", "fputs", "putc", "fputc", "puts",
        "fprintf", "printf", "dprintf", "vdprintf", "tcgetattr", "tcsetattr", "ioctl", "select", "poll", "sleep",
        "usleep", "nanosleep", "clock", "localtime", "gmtime", "mktime", "difftime", "ctime", "asctime", "strtol",
        "strtoul", "strtoll", "strtoull", "strtod", "strtof", "strtold", "atoll", "srand", "rand_r", "srandom",
        "getpid", "getppid", "getuid", "geteuid", "pclose", "waitpid", "wait", "execv",
        "execvp", "execve", "execl", "execlp", "socket", "connect", "bind", "listen", "accept", "send", "sendto",
        "shutdown", "setsockopt", "getsockopt", "getaddrinfo", "freeaddrinfo", "htons", "htonl", "ntohs", "ntohl",
        "fsync", "ftruncate", "truncate", "mmap", "munmap", "mprotect", "dlclose", "dlerror", "tmpfile", "fflush",
        "getline", "getdelim", "wcwidth", "wcslen", "mbrtowc", "wcrtomb", "mblen", "mbtowc", "wctomb", "strsignal",
        "sysconf", "isatty", "ttyname", "uname", "gethostname", "times", "getrusage", "posix_memalign",
        "aligned_alloc", "malloc_usable_size", "reallocarray", "ldexp", "pow", "sqrt", "floor", "ceil", "fabs",
        "exp", "log", "log10", "log2", "sin", "cos", "tan", "atan", "atan2", "fmod", "round", "trunc",
    };
    if (call->call.is_indirect) return false;
    if (is_quiet_libc(call) || find_borrowing_libc(call) >= 0) return true;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(call->call.func_name, names[i]) == 0) return true;
    }
    return false;
}

bool mir_is_harmless_libc(const MirRvalue *call) {
    if (call->call.calls_back) return false;
    if (is_quiet_libc(call)) return true;
    if (find_borrowing_libc(call) < 0) return false;
    // `memset(t, 0, sizeof(*t))` sets the pointers in `*t`, but `strcpy(s, t)` sets none
    for (int a = 0; a < call->call.arg_count; a++) {
        const HirType *ty = call->call.args[a].type;
        if (type_is_pointer(ty) && !type_is_ptr_to_const(ty) && !hir_is_integer(ty->pointee)) return false;
    }
    return true;
}

// Whether nothing is known about what `call` does with its arguments
static bool is_unknown_call(const ResultFlows *flows, const MirRvalue *call) {
    return !find_flow(flows, call) && find_borrowing_libc(call) < 0;
}

// The parameters that the result of `call` may point into, as a bit set
static uint64_t result_flow(const ResultFlows *flows, const MirRvalue *call) {
    const ResultFlow *flow = find_flow(flows, call);
    if (flow) return flow->params;
    int k = find_borrowing_libc(call);
    return k >= 0 && borrowing_libc[k].returned >= 0 ? (uint64_t)1 << borrowing_libc[k].returned : 0;
}

typedef struct {
    bool kept;       // May be freed, or stored where it outlives the call
    bool returned;   // The result may point into it
    bool numbered;   // Its address may become a number, see becomes_number
    bool freed;      // It may be freed: by `free` or `realloc`, or by a function that frees it
} ArgUse;

// Whether a pointer of type `result` cannot point into what an argument of type `arg` does,
// going by their types: `const char *name(int id, size_t *len)` does not return a `len`.
// `char *` and `void *` arguments, structs and pointers may hold anything.
static bool cannot_point_into(const HirType *result, const HirType *arg) {
    if (!result || !arg || result->kind != HIR_TY_POINTER || arg->kind != HIR_TY_POINTER) return false;
    const HirType *to = result->pointee, *from = arg->pointee;
    if (!to || !from || to->kind == HIR_TY_VOID || to->kind == from->kind) return false;
    return (hir_is_integer(from) && from->kind != HIR_TY_CHAR) || from->kind == HIR_TY_FLOAT ||
           from->kind == HIR_TY_DOUBLE || from->kind == HIR_TY_LONG_DOUBLE;
}

// Whether no memory is freed during `call`
static bool frees_nothing(const ResultFlows *flows, const MirRvalue *call) {
    if (call->call.atomic_op) return true;
    const ResultFlow *flow = find_flow(flows, call);
    if (!flow && call->call.calls_back) return false;
    return flow ? !flow->may_free : find_borrowing_libc(call) >= 0 || is_quiet_libc(call);
}

// What `call` may do with the pointer in argument `a`, on the safe side
static ArgUse arg_use(const ResultFlows *flows, const MirRvalue *call, int a) {
    if (call->call.has_varargs && a >= call->call.fixed_arg_count) return (ArgUse){0};
    if (a >= 64) return (ArgUse){ .kept = true, .returned = true };
    // An atomic built-in only borrows the memory it works on, and keeps a pointer it stores there
    if (call->call.atomic_op) return (ArgUse){ .kept = !atomic_derefs_arg(call, a) };
    bool is_free = !call->call.is_indirect && a == 0 &&
                   (strcmp(call->call.func_name, "free") == 0 || strcmp(call->call.func_name, "realloc") == 0);
    const ResultFlow *flow = find_flow(flows, call);
    if (flow) return (ArgUse){ flow->kept >> a & 1, flow->returned >> a & 1, flow->numbered >> a & 1, flow->freed >> a & 1 };
    int k = find_borrowing_libc(call);
    if (k >= 0) return (ArgUse){ .returned = borrowing_libc[k].returned == a };
    // Unknown: only a pointer to `const` is a borrow for certain
    const HirType *ty = call->call.args[a].type;
    bool is_const = ty && ty->kind == HIR_TY_POINTER && ty->pointee && ty->pointee->is_const;
    return (ArgUse){ .kept = !is_const || is_free, .returned = !cannot_point_into(call->call.result_type, ty), .freed = is_free };
}

// Whether pointer value `op` points into a local. PROV_LOCAL_STACK: into an array inside it,
// such as `buf` or `s.buf`, or a pointer computed from one. PROV_LOCAL_LOAN: another
// pointer to a local, such as `p` after `p = &x`. Else PROV_UNKNOWN. Sets the local's id.
static PtrProvenance operand_target(const CheckCtx *cx, const SlotInfo *slots, MirOperand op, MirLocalId *target) {
    if (op.kind != MIR_OP_COPY || !op.type) return PROV_UNKNOWN;
    bool is_array = op.type->kind == HIR_TY_ARRAY;   // Its address is the pointer
    if (is_array && !op.place.deref) {
        *target = op.place.local;
        return PROV_LOCAL_STACK;
    }
    if (!is_array && (op.type->kind != HIR_TY_POINTER || op.place.deref)) return PROV_UNKNOWN;
    uint32_t s = is_array ? op.place.local : slot_of_place(cx->t, op.place);
    if (s == NO_SLOT || (slots[s].prov != PROV_LOCAL_STACK && slots[s].prov != PROV_LOCAL_LOAN)) return PROV_UNKNOWN;
    *target = slots[s].target_local;
    return slots[s].prov == PROV_LOCAL_STACK && slots[s].in_array ? PROV_LOCAL_STACK : PROV_LOCAL_LOAN;
}

// The same for the pointer that `rhs` computes: `buf + 1`, `(char *)p`, `&p[1]`, `strcpy(buf, s)`
static PtrProvenance rvalue_target(const CheckCtx *cx, const SlotInfo *slots, const MirRvalue *rhs,
                                   MirLocalId *target) {
    switch (rhs->kind) {
        case MIR_RV_USE:    return operand_target(cx, slots, rhs->use, target);
        case MIR_RV_CAST:   return operand_target(cx, slots, rhs->cast_from, target);
        case MIR_RV_BINARY: return operand_target(cx, slots, rhs->binary.lhs, target);
        case MIR_RV_REF: {
            MirPlace place = rhs->ref_place;
            const HirType *ty = mir_place_type(cx->body, place);
            if (!place.deref) {
                *target = place.local;
                return ty && ty->kind == HIR_TY_ARRAY ? PROV_LOCAL_STACK : PROV_LOCAL_LOAN;
            }
            const SlotInfo *base = &slots[place.local];
            if (base->prov != PROV_LOCAL_STACK && base->prov != PROV_LOCAL_LOAN) return PROV_UNKNOWN;
            *target = base->target_local;
            return base->prov == PROV_LOCAL_STACK && base->in_array ? PROV_LOCAL_STACK : PROV_LOCAL_LOAN;
        }
        case MIR_RV_CALL: {
            PtrProvenance found = PROV_UNKNOWN;
            uint64_t params = 0;
            for (int a = 0; a < rhs->call.arg_count && a < 64 && found != PROV_LOCAL_STACK; a++) {
                MirLocalId local;
                PtrProvenance prov = operand_target(cx, slots, rhs->call.args[a], &local);
                if (prov == PROV_UNKNOWN) continue;
                if (!params) params = result_flow(cx->flows, rhs);
                if (!params) break;
                if (!(params >> a & 1)) continue;
                found = prov;
                *target = local;
            }
            return found;
        }
        default: return PROV_UNKNOWN;
    }
}

// The slot that owns the heap memory which pointer value `op` points into, if any
static uint32_t operand_heap_owner(const CheckCtx *cx, const SlotInfo *slots, MirOperand op, bool of_borrow_only) {
    if (op.kind != MIR_OP_COPY || !type_is_pointer(op.type) || op.place.deref) return NO_SLOT;
    uint32_t s = slot_of_place(cx->t, op.place);
    if (s == NO_SLOT) return NO_SLOT;
    if (slots[s].prov == PROV_HEAP_BORROW) return is_moved(slots[s].state) ? NO_SLOT : slots[s].target_local;
    return !of_borrow_only && slots[s].prov == PROV_HEAP && slots[s].state == STATE_INIT ? s : NO_SLOT;
}

// The same for the pointer that `rhs` computes from an owned one. The borrow checker
// follows `&*p` and conversions to `const T *`.
static uint32_t heap_owner(const CheckCtx *cx, const SlotInfo *slots, const MirRvalue *rhs) {
    switch (rhs->kind) {
        case MIR_RV_BINARY: return operand_heap_owner(cx, slots, rhs->binary.lhs, false);
        case MIR_RV_CAST:   return operand_heap_owner(cx, slots, rhs->cast_from, true);
        case MIR_RV_REF:
            if (!rhs->ref_place.deref || slots[rhs->ref_place.local].prov != PROV_HEAP_BORROW) return NO_SLOT;
            return slots[rhs->ref_place.local].target_local;
        case MIR_RV_CALL:
            for (int a = 0; a < rhs->call.arg_count; a++) {
                if (!arg_use(cx->flows, rhs, a).returned) continue;
                MirOperand arg = rhs->call.args[a];
                uint32_t owner = operand_heap_owner(cx, slots, arg, false), lo, hi;
                if (owner != NO_SLOT) return owner;
                if (arg.kind != MIR_OP_COPY || !place_field_slots(cx->t, arg.place, arg.type, &lo, &hi)) continue;
                for (uint32_t f = lo; f < hi; f++) {
                    if (slots[f].prov == PROV_HEAP_BORROW && !is_moved(slots[f].state)) return slots[f].target_local;
                }
            }
            return NO_SLOT;
        default: return NO_SLOT;
    }
}

// Whether parameter `p` is set anywhere in the function, so that `*p` may be other memory
// at different times
// The number of parameter `l` among the parameters, as bits of ResultFlow count them; 64 from
// the 65th on, which have no bit
static int param_index(const MirBody *body, MirLocalId l) {
    int index = 0;
    for (MirLocalId k = 0; k < l; k++) index += body->locals[k].is_param;
    return index < 64 ? index : 64;
}

// How many statements set local `l`; INT_MAX if its address is taken, which may let
// something else set it
static int local_set_count(const MirBody *body, MirLocalId l) {
    int count = 0;
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind == MIR_STMT_ASSIGN && !st->assign.lhs.deref && st->assign.lhs.local == l) count++;
            if (st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_REF &&
                !st->assign.rhs.ref_place.deref && st->assign.rhs.ref_place.local == l) return INT_MAX;
        }
    }
    return count;
}

static bool is_param_set(const MirBody *body, MirLocalId p) {
    return local_set_count(body, p) > 0;
}

// Whether named local `l` keeps the one pointer it is set to, as a parameter that is never
// set does: it is set once, by its initialization
static bool is_set_once(const MirBody *body, MirLocalId l) {
    return local_set_count(body, l) == 1;
}

// `fresh` becomes another name for `owner`, a parameter-owned pointer
static void make_alias(SlotInfo *fresh, uint32_t owner) {
    fresh->prov = PROV_HEAP_BORROW;
    fresh->target_local = owner;
    fresh->is_alias = 1;
    fresh->param_owned = 0;
    fresh->held = 0;
}

// The slot that owns, or is, the memory that local pointer `l` points into: an owned heap block,
// or a local array or struct; NO_SLOT if not known
static uint32_t holder_of(const CheckCtx *cx, const SlotInfo *slots, MirLocalId l) {
    if (l >= cx->t->n_locals) return NO_SLOT;
    const SlotInfo *si = &slots[l];
    if (si->state != STATE_INIT) return NO_SLOT;
    if (si->prov == PROV_HEAP) return l;
    if (si->prov == PROV_HEAP_BORROW || si->prov == PROV_LOCAL_STACK) return si->target_local;
    return NO_SLOT;
}

// `*lhs = rhs`: if `rhs` is the address of a local, the memory `lhs` is in now holds it
static void note_held_store(const CheckCtx *cx, SlotInfo *slots, MirPlace lhs, const MirRvalue *rhs) {
    if (!type_is_pointer(mir_place_type(cx->body, lhs))) return;
    MirLocalId target;
    if (rvalue_target(cx, slots, rhs, &target) == PROV_UNKNOWN || target == NO_SLOT) return;
    uint32_t holder = holder_of(cx, slots, lhs.local);
    if (holder == NO_SLOT || holder == target || holder >= cx->t->n_slots) return;
    slots[holder].held = target + 1;
    slots[holder].held_dead = HELD_LIVE;
}

// Reading pointer `op` from memory that holds the address of a local: an error once the local
// is gone. While it exists, `loaned` (if given) gets the local, which the pointer may point to.
static void check_held_read(const CheckCtx *cx, const SlotInfo *slots, MirOperand op, Span span,
                            MirLocalId *loaned) {
    if (op.kind != MIR_OP_COPY || !op.place.deref || !type_is_pointer(op.type)) return;
    uint32_t holder = holder_of(cx, slots, op.place.local);
    if (holder == NO_SLOT || holder >= cx->t->n_slots || !slots[holder].held) return;
    const SlotInfo *h = &slots[holder];
    MirLocalId local = h->held - 1;
    if (h->held_dead == HELD_LIVE) {
        if (loaned) *loaned = local;
        return;
    }
    if (!cx->emit_errors || cx->reported[holder]) return;
    char msg[320], label[160];
    const char *name = slot_name(cx->body, cx->t, holder), *target = cx->body->locals[local].name;
    snprintf(msg, sizeof(msg),
             h->held_dead == HELD_DEAD
                 ? "use of dangling pointer stored in `%s`: `%s` is no longer in scope"
                 : "use of pointer stored in `%s`, which may dangle: `%s` is out of scope on some paths",
             name, target);
    snprintf(label, sizeof(label), "read after `%s` went out of scope", target);
    diag_emit(cx->diag, DIAG_ERROR, span, msg, label);
    cx->reported[holder] = true;
}

// What `not_alloc` the pointer in operand `op` has: `&x`, `buf`, `"text"`, or a slot's
static void not_alloc_of(const CheckCtx *cx, const SlotInfo *slots, MirOperand op, Span span, SlotInfo *out) {
    out->not_alloc = out->not_alloc_span = 0;
    if (op.kind == MIR_OP_CONST_STR) {
        out->not_alloc = NOT_ALLOC_STRING;
    } else if (op.kind == MIR_OP_COPY && op.type && op.type->kind == HIR_TY_ARRAY && op.place.deref) {
        // `gbuf`, which is `*&gbuf`: an array in the memory the pointer points to
        MirOperand base = { .kind = MIR_OP_COPY, .place = { .local = op.place.local } };
        not_alloc_of(cx, slots, base, span, out);
        return;
    } else if (op.kind == MIR_OP_COPY && op.type && op.type->kind == HIR_TY_ARRAY &&
               op.place.local < cx->t->n_locals && (op.place.field || !cx->body->locals[op.place.local].is_param)) {
        out->not_alloc = NOT_ALLOC_LOCAL;   // `buf`, `s.name`; an array parameter is a pointer
    } else if (op.kind == MIR_OP_COPY && !op.place.deref) {
        uint32_t s = slot_of_place(cx->t, op.place);
        if (s != NO_SLOT && slots[s].state == STATE_INIT) {
            out->not_alloc = slots[s].not_alloc;
            out->not_alloc_span = slots[s].not_alloc_span;
        }
        return;
    }
    if (out->not_alloc) out->not_alloc_span = span_id(cx->spans, span);
}

static void not_alloc_transfer(const CheckCtx *cx, const SlotInfo *slots, SlotInfo *fresh, const MirRvalue *rhs,
                               Span span) {
    fresh->not_alloc = fresh->not_alloc_span = 0;
    switch (rhs->kind) {
        case MIR_RV_USE:    not_alloc_of(cx, slots, rhs->use, span, fresh); break;
        case MIR_RV_CAST:   not_alloc_of(cx, slots, rhs->cast_from, span, fresh); break;
        case MIR_RV_BINARY:   // `p + 1`
            if (rhs->binary.lhs.type && (rhs->binary.lhs.type->kind == HIR_TY_POINTER ||
                                         rhs->binary.lhs.type->kind == HIR_TY_ARRAY)) {
                not_alloc_of(cx, slots, rhs->binary.lhs, span, fresh);
            }
            break;
        case MIR_RV_REF:
            if (!rhs->ref_place.deref) {
                // `&x`, `&s.f`; a parameter is a local too
                fresh->not_alloc = NOT_ALLOC_LOCAL;
                fresh->not_alloc_span = span_id(cx->spans, span);
            } else {
                // `&p->f` is in the same memory as `*p`
                MirOperand base = { .kind = MIR_OP_COPY, .place = { .local = rhs->ref_place.local } };
                not_alloc_of(cx, slots, base, span, fresh);
            }
            break;
        case MIR_RV_GLOBAL_ADDR:
            fresh->not_alloc = NOT_ALLOC_GLOBAL;
            fresh->not_alloc_span = span_id(cx->spans, span);
            break;
        case MIR_RV_FUNC_ADDR:
            fresh->not_alloc = NOT_ALLOC_FUNCTION;
            fresh->not_alloc_span = span_id(cx->spans, span);
            break;
        default:
            break;
    }
}

// `free(&x)`, `free("text")`, `realloc(buf, n)`: memory that `malloc` did not give
static void check_free_not_alloc(const CheckCtx *cx, const SlotInfo *slots, const MirRvalue *rhs, Span span) {
    if (!cx->emit_errors || rhs->call.is_indirect || rhs->call.arg_count < 1) return;
    const char *fn = rhs->call.func_name;
    if (strcmp(fn, "free") != 0 && strcmp(fn, "realloc") != 0) return;
    SlotInfo info;
    not_alloc_of(cx, slots, rhs->call.args[0], span, &info);
    if (!info.not_alloc) return;
    static const char *const what[] = { "", "a local variable", "a global variable", "a function", "a string literal",
                                        "a variable, a function or a string literal" };
    char msg[320], label[160], name[96] = "";
    MirOperand arg = rhs->call.args[0];
    if (arg.kind == MIR_OP_COPY) {
        uint32_t s = slot_of_place(cx->t, arg.place);
        if (s != NO_SLOT && !(s < cx->t->n_locals && cx->body->locals[s].is_temp)) {
            snprintf(name, sizeof(name), "%s", slot_name(cx->body, cx->t, s));
        }
    }
    bool is_array = arg.kind == MIR_OP_COPY && arg.type && arg.type->kind == HIR_TY_ARRAY;
    if (name[0] && is_array && info.not_alloc == NOT_ALLOC_LOCAL && !arg.place.field) {
        snprintf(msg, sizeof(msg), "cannot %s `%s`: it is a local array, which was not allocated", fn, name);
    } else if (name[0] && is_array) {
        snprintf(msg, sizeof(msg), "cannot %s `%s`: it is an array in %s, which was not allocated", fn, name,
                 info.not_alloc == NOT_ALLOC_LOCAL ? "a local variable" : what[info.not_alloc]);
    } else if (name[0]) {
        snprintf(msg, sizeof(msg), "cannot %s `%s`: it points to %s, which was not allocated", fn, name,
                 what[info.not_alloc]);
    } else {
        snprintf(msg, sizeof(msg), "cannot %s the address of %s, which was not allocated", fn, what[info.not_alloc]);
    }
    snprintf(label, sizeof(label), "`%s` takes only memory from `malloc`, `calloc` or `realloc`", fn);
    diag_emit(cx->diag, DIAG_ERROR, span, msg, label);
    Span from = span_at(cx->spans, info.not_alloc_span);
    if (name[0] && from.file) diag_emit(cx->diag, DIAG_NOTE, from, "the address comes from here", "taken here");
}

static void transfer_stmt(const CheckCtx *cx, SlotInfo *slots, const MirStmt *stmt) {
    const MirBody *body = cx->body;
    const SlotTable *t = cx->t;

    if (stmt->kind == MIR_STMT_STORAGE_DEAD) {
        MirLocalId dead = stmt->dead_local;
        // An owned allocation is freed here, unless it was moved or freed before
        for (uint32_t i = 0; i <= t->count[dead]; i++) {
            uint32_t owner = i == 0 ? dead : t->first[dead] + i - 1;
            if (slots[owner].prov != PROV_HEAP || slots[owner].state != STATE_INIT) continue;
            for (uint32_t s = 0; s < t->n_slots; s++) {
                if (slots[s].prov != PROV_HEAP_BORROW || slots[s].target_local != owner) continue;
                if (is_moved(slots[s].state)) slots[s].target_local = NO_SLOT;
                else if (slots[s].state != STATE_FREED) slots[s].state = STATE_DANGLING;
            }
        }
        // Invalidate any pointer (local or struct field) borrowing this dying stack local!
        for (uint32_t i = 0; i < t->n_slots; i++) {
            if (slots[i].prov == PROV_LOCAL_STACK && slots[i].target_local == dead) {
                slots[i].state = STATE_DANGLING;
            }
            if (slots[i].held == dead + 1) slots[i].held_dead = HELD_DEAD;
        }
        for (uint32_t i = 0; i <= t->count[dead]; i++) slots[i == 0 ? dead : t->first[dead] + i - 1].held = 0;
        return;
    }

    if (stmt->kind != MIR_STMT_ASSIGN) return;

    MirPlace lhs = stmt->assign.lhs;
    MirRvalue rhs = stmt->assign.rhs;
    Span span = stmt->span;

    // If writing through a dereference `*ptr = val`, `ptr` itself is being read/dereferenced!
    if (lhs.deref) {
        check_slot_read(cx, slots, lhs.local, READ_DEREF, span);
    }

    // Check operands read on the RHS
    switch (rhs.kind) {
        case MIR_RV_USE:
            check_operand_read(cx, slots, rhs.use, span);
            break;
        case MIR_RV_REF:
            if (rhs.ref_place.deref) {
                check_slot_read(cx, slots, rhs.ref_place.local, READ_DEREF, span);
            }
            break;
        case MIR_RV_UNARY:
            check_operand_read(cx, slots, rhs.unary.operand, span);
            break;
        case MIR_RV_CAST:
            check_operand_read(cx, slots, rhs.cast_from, span);
            break;
        case MIR_RV_VA_START:
        case MIR_RV_VA_ARG:
            check_operand_read(cx, slots, rhs.va_ap, span);
            break;
        case MIR_RV_GLOBAL_ADDR:
        case MIR_RV_FUNC_ADDR:
        case MIR_RV_ZERO:
            break;
        case MIR_RV_BINARY:
            check_operand_read(cx, slots, rhs.binary.lhs, span);
            check_operand_read(cx, slots, rhs.binary.rhs, span);
            break;
        case MIR_RV_CALL:
            if (rhs.call.is_indirect) check_slot_read(cx, slots, rhs.call.callee, READ_CALL, span);
            for (int a = 0; a < rhs.call.arg_count; a++) {
                // `free(p)` on a freed `p` is reported below as a double free
                if (a == 0 && strcmp(rhs.call.func_name, "free") == 0 &&
                    rhs.call.args[0].kind == MIR_OP_COPY) {
                    uint32_t s = slot_of_place(t, rhs.call.args[0].place);
                    if (s != NO_SLOT &&
                        (slots[s].state == STATE_FREED || slots[s].state == STATE_MAYBE_FREED)) {
                        continue;
                    }
                }
                check_operand_read(cx, slots, rhs.call.args[a], span);
                // An atomic built-in dereferences its pointers: `__atomic_load_n(p, ...)` is `*p`
                if (atomic_derefs_arg(&rhs, a) && rhs.call.args[a].kind == MIR_OP_COPY &&
                    !rhs.call.args[a].place.deref) {
                    uint32_t s = slot_of_place(t, rhs.call.args[a].place);
                    if (s != NO_SLOT) check_slot_read(cx, slots, s, READ_DEREF, span);
                }
            }
            break;
    }

    // Catch storing a stack-local borrow into an outliving pointer parameter (`*out_ptr = &local`).
    // When the parameter is never changed, check_kept_address follows the store instead: it
    // is fine if the function stores something else there while the local exists.
    if (cx->emit_errors && lhs.deref && body->locals[lhs.local].is_param && is_param_set(body, lhs.local) &&
        rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY) {
        MirLocalId target;
        if (operand_target(cx, slots, rhs.use, &target) != PROV_UNKNOWN) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "dangling pointer: cannot store address of stack variable `%s` into outliving pointer `%s`",
                     body->locals[target].name, body->locals[lhs.local].name);
            diag_emit(cx->diag, DIAG_ERROR, span, msg,
                      "borrowed local does not live long enough");
        }
    }

    if (rhs.kind == MIR_RV_CALL) check_free_not_alloc(cx, slots, &rhs, span);

    // Handle `free(ptr)` ownership transition & double-free detection
    if (rhs.kind == MIR_RV_CALL && strcmp(rhs.call.func_name, "free") == 0 &&
        rhs.call.arg_count >= 1 && rhs.call.args[0].kind == MIR_OP_COPY) {
        uint32_t s = alias_owner(cx, slots, slot_of_place(t, rhs.call.args[0].place));
        if (s != NO_SLOT) {
            if (cx->emit_errors && !cx->reported[s] &&
                (slots[s].state == STATE_FREED || slots[s].state == STATE_MAYBE_FREED)) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "double free of pointer `%s` (value already freed)",
                         slot_name(body, t, s));
                diag_emit(cx->diag, DIAG_ERROR, span, msg, "freed a second time here");
                cx->reported[s] = true;
            }
            if (cx->emit_errors && !cx->reported[s] && slots[s].prov == PROV_HEAP_BORROW && slots[s].state == STATE_INIT) {
                char msg[320];
                const char *owner = slot_name(body, t, slots[s].target_local);
                if (s < t->n_locals && body->locals[s].is_temp) {
                    snprintf(msg, sizeof(msg), "cannot free a pointer computed from `%s`, which owns the memory", owner);
                } else {
                    snprintf(msg, sizeof(msg), "cannot free `%s`: it was computed from `%s`, which owns the memory",
                             slot_name(body, t, s), owner);
                }
                diag_emit(cx->diag, DIAG_ERROR, span, msg, "free the owner instead");
                cx->reported[s] = true;
            }
            if (slots[s].prov == PROV_HEAP) release_borrows(cx, slots, s, true);
            slots[s].state = STATE_FREED;
            slots[s].held = 0;
        }
    }

    // `realloc(p, n)` may move the memory, and free the old block: pointers computed from `p`
    // point into freed memory, while the result takes over from `p`
    if (rhs.kind == MIR_RV_CALL && !rhs.call.is_indirect && strcmp(rhs.call.func_name, "realloc") == 0 &&
        rhs.call.arg_count >= 1 && rhs.call.args[0].kind == MIR_OP_COPY) {
        uint32_t s = slot_of_place(t, rhs.call.args[0].place);
        if (s != NO_SLOT && slots[s].prov == PROV_HEAP) release_borrows(cx, slots, s, true);
    }

    // Passing an owned heap pointer (or a struct holding some) to a function moves it there
    if (rhs.kind == MIR_RV_CALL && strcmp(rhs.call.func_name, "free") != 0) {
        for (int a = 0; a < rhs.call.arg_count; a++) {
            if (arg_takes_ownership(&rhs, a)) check_move_operand(cx, slots, rhs.call.args[a], span);
        }
    }

    for (int i = 0; i < stmt->given_up_count; i++) {
        uint32_t s = stmt->given_up[i];
        // A local copy of a parameter it may free is another name for it, below
        if (!lhs.deref && s < t->n_slots && slots[s].param_owned && slots[s].prov == PROV_HEAP) continue;
        slot_move_out(cx, slots, s, span);
    }

    if (rhs.kind == MIR_RV_REF && !rhs.ref_place.deref) {
        // The new owner may have freed what a moved pointer still points to
        uint32_t s = slot_of_place(t, rhs.ref_place);
        if (s != NO_SLOT && is_moved(slots[s].state)) check_slot_read(cx, slots, s, READ_VALUE, span);
        // `&box` is fine after `add(box.text);`, but not when a local got it and may free it
        uint32_t lo, hi;
        if (place_field_slots(t, rhs.ref_place, mir_place_type(body, rhs.ref_place), &lo, &hi)) {
            for (uint32_t f = lo; f < hi; f++) {
                if (is_moved(slots[f].state) && slots[f].prov == PROV_HEAP_BORROW) {
                    check_slot_read(cx, slots, f, READ_VALUE, span);
                }
            }
        }
        // `scanf("%d", &x)`: whoever gets the address may set `x`, unless it is `const T *`
        if (s != NO_SLOT && !type_is_ptr_to_const(mir_place_type(body, lhs)) &&
            (slots[s].state == STATE_UNINIT || slots[s].state == STATE_MAYBE_UNINIT)) {
            slots[s].state = STATE_INIT;
        }
        check_escape_place(cx, slots, rhs.ref_place);
    }

    // Pointers read from memory that holds the address of a local, and stores of one there
    MirLocalId loaned_local = NO_SLOT;
    if (rhs.kind == MIR_RV_USE || rhs.kind == MIR_RV_CAST) {
        check_held_read(cx, slots, rhs.kind == MIR_RV_USE ? rhs.use : rhs.cast_from, span, &loaned_local);
    } else if (rhs.kind == MIR_RV_CALL) {
        for (int a = 0; a < rhs.call.arg_count; a++) check_held_read(cx, slots, rhs.call.args[a], span, NULL);
    } else if (rhs.kind == MIR_RV_BINARY) {
        check_held_read(cx, slots, rhs.binary.lhs, span, NULL);
        check_held_read(cx, slots, rhs.binary.rhs, span, NULL);
    }
    if (lhs.deref) note_held_store(cx, slots, lhs, &rhs);

    // Whole-struct assignment: each pointer field moves into the matching destination field
    HirType *lhs_ty = mir_place_type(body, lhs);
    uint32_t dlo, dhi, slo, shi;
    if (place_field_slots(t, lhs, lhs_ty, &dlo, &dhi)) {
        if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
            place_field_slots(t, rhs.use.place, rhs.use.type, &slo, &shi) &&
            shi - slo == dhi - dlo) {
            if (slo != dlo) {
                for (uint32_t i = 0; i < dhi - dlo; i++) {
                    SlotInfo v = slots[slo + i];
                    if (v.prov == PROV_HEAP) slot_give_to(cx, slots, slo + i, dlo + i, span);
                    else if (slots[dlo + i].prov == PROV_HEAP) release_borrows(cx, slots, dlo + i, false);
                    slots[dlo + i] = v;
                }
            }
        } else {
            if (rhs.kind == MIR_RV_USE) check_move_operand(cx, slots, rhs.use, span);
            for (uint32_t i = dlo; i < dhi; i++) {
                if (slots[i].prov == PROV_HEAP) release_borrows(cx, slots, i, false);
                slots[i] = (SlotInfo){ .state = STATE_INIT };
                // `struct S s = { 0 };` leaves its pointers null
                if (rhs.kind == MIR_RV_ZERO) set_null(cx, &slots[i], i, span);
            }
        }
        if (!lhs.field) slots[lhs.local] = (SlotInfo){ .state = STATE_INIT };
        return;
    }

    // MIR sets an `__int128` by its two halves, one after the other
    if (!lhs.deref && lhs.field && lhs.local < t->n_locals && body->locals[lhs.local].type &&
        body->locals[lhs.local].type->kind == HIR_TY_INT128) {
        slots[lhs.local] = (SlotInfo){ .state = STATE_INIT };
        return;
    }
    uint32_t dst = slot_of_place(t, lhs);
    if (dst == NO_SLOT) {
        // Storing through `*p` / `p->f` hands ownership to memory we do not track, but for
        // the memory it points into, as in `node->next = node`: that does not outlive itself
        if (rhs.kind == MIR_RV_USE && !stores_into_itself(t, slots, lhs, rhs.use)) {
            check_move_operand(cx, slots, rhs.use, span);
        }
        return;
    }

    SlotInfo fresh = { .state = STATE_INIT };
    bool has_moved = false;
    if (rhs.kind == MIR_RV_REF && !rhs.ref_place.deref) {
        fresh.prov = PROV_LOCAL_STACK;
        fresh.target_local = rhs.ref_place.local;
    } else if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY) {
        uint32_t src = slot_of_place(t, rhs.use.place);
        if (src != NO_SLOT) {
            fresh = slots[src];
            if (dst < t->n_locals && body->locals[dst].is_borrow) {
                // Borrowed, not moved; a bad `src` was already reported by the read above
                fresh.state = STATE_INIT;
                if (fresh.prov == PROV_HEAP) fresh.prov = PROV_UNKNOWN;
            } else if (src != dst && fresh.prov == PROV_HEAP && fresh.param_owned) {
                make_alias(&fresh, src);
            } else if (src != dst) {
                has_moved = fresh.prov == PROV_HEAP;
                if (has_moved) slot_give_to(cx, slots, src, dst, span);
            }
        }
    } else if (is_malloc_call(rhs)) {
        fresh.prov = PROV_HEAP;
    }
    MirLocalId target = NO_SLOT;   // Set when `prov` is not PROV_UNKNOWN
    PtrProvenance prov = type_is_pointer(lhs_ty) ? rvalue_target(cx, slots, &rhs, &target) : PROV_UNKNOWN;
    if (prov == PROV_LOCAL_STACK || (prov == PROV_LOCAL_LOAN && fresh.prov != PROV_LOCAL_STACK)) {
        fresh.prov = prov;
        fresh.target_local = target;
        fresh.in_array = prov == PROV_LOCAL_STACK;
    }
    uint32_t owner = fresh.prov == PROV_UNKNOWN && type_is_pointer(lhs_ty) ? heap_owner(cx, slots, &rhs) : NO_SLOT;
    if (owner != NO_SLOT && owner != dst) {
        fresh.prov = PROV_HEAP_BORROW;
        fresh.target_local = owner;
    }
    // `state = (gz_statep)file`: a cast of a parameter it may free is another name for it
    if (rhs.kind == MIR_RV_CAST && rhs.cast_from.kind == MIR_OP_COPY && !rhs.cast_from.place.deref &&
        type_is_pointer(lhs_ty)) {
        uint32_t src = alias_owner(cx, slots, slot_of_place(t, rhs.cast_from.place));
        if (src != NO_SLOT && src != dst && src < t->n_slots && slots[src].prov == PROV_HEAP &&
            slots[src].param_owned && slots[src].state == STATE_INIT) {
            make_alias(&fresh, src);
        }
    }
    if (!has_moved && (slots[dst].prov == PROV_HEAP || fresh.prov == PROV_HEAP)) release_borrows(cx, slots, dst, false);
    if (fresh.prov == PROV_HEAP_BORROW && fresh.target_local == dst) fresh.prov = PROV_UNKNOWN;
    // A pointer read from where the address of a live local is kept may be that address
    if (loaned_local != NO_SLOT && fresh.prov == PROV_UNKNOWN && type_is_pointer(lhs_ty)) {
        fresh.prov = PROV_LOCAL_STACK;
        fresh.target_local = loaned_local;
        fresh.in_array = 0;
    }
    not_alloc_transfer(cx, slots, &fresh, &rhs, span);
    null_transfer(cx, slots, &fresh, dst, &rhs, span);
    slots[dst] = fresh;
}

static void check_terminator(const CheckCtx *cx, const SlotInfo *slots, const MirTerminator *term) {
    if (term->kind == MIR_TERM_SWITCH_INT) {
        check_operand_read(cx, slots, term->switch_int.cond, term->span);
    } else if (term->kind == MIR_TERM_RETURN && term->has_return_val) {
        MirOperand rv = term->return_val;
        uint32_t s = rv.kind == MIR_OP_COPY ? slot_of_place(cx->t, rv.place) : NO_SLOT;
        bool returns_local_ptr = s != NO_SLOT && slots[s].prov == PROV_LOCAL_STACK;
        if (!returns_local_ptr) {
            check_operand_read(cx, slots, rv, term->span);
            // `h->ip = &x; return h;`: every local is gone when the caller gets `h`
            if (s != NO_SLOT && slots[s].held && slots[s].prov == PROV_HEAP && strcmp(cx->body->name, "main") != 0) {
                char msg[320];
                snprintf(msg, sizeof(msg), "cannot return `%s`: it holds the address of local variable `%s`",
                         slot_name(cx->body, cx->t, s), cx->body->locals[slots[s].held - 1].name);
                diag_emit(cx->diag, DIAG_ERROR, term->span, msg, "the local is gone when the caller uses it");
            }
        } else {
            // Reject returning a pointer to a local stack variable (`return &local;`)!
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "cannot return reference to local variable `%s` (dangling stack pointer)",
                     cx->body->locals[slots[s].target_local].name);
            diag_emit(cx->diag, DIAG_ERROR, term->span, msg,
                      "returns a pointer to data owned by the current function");
        }
    }
}

// ----------------------------------------------------------------------------
// Borrow checking: shared & mutable loans with liveness-based (NLL) lifetimes
// ----------------------------------------------------------------------------
//
// A *loan* is created by `&x` / `&s.f` (stack memory of a local), by `&*p` /
// `&p->f` (the memory `p` points to), or by converting `p` to `const T *`
// (a shared loan on `*p`). Storing it in a `const T *` makes it shared;
// otherwise it is mutable. A loan stays alive while any slot that may hold a
// pointer derived from it is still going to be used (liveness), so, as in
// Rust's NLL, a borrow ends at its last use rather than at the end of a scope.
//
// While a loan is alive, conflicting accesses to the borrowed memory, other
// than through the borrowing pointer, are errors:
//   shared loan:  no assignment, mutable borrow, move or free()
//   mutable loan: no access at all (not even a read or a shared borrow)
// Array elements (`a[i]` is pointer arithmetic on the array) are not tracked.

typedef struct {
    bool deref;          // true: the memory slot `key` points to (`*p`); false: stack bytes of local `key`
    uint32_t key;
    size_t lo, hi;       // The bytes of it, or all if `hi` is 0
} BorrowPlace;

typedef struct {
    BorrowPlace place;
    bool mut;
    Span span;
    char name[96];
} Loan;

typedef enum {
    ACC_READ,            // Read the value
    ACC_WRITE,           // Assign to it
    ACC_BORROW_SHARED,   // Create a shared loan on it
    ACC_BORROW_MUT,      // Create a mutable loan on it
    ACC_MOVE,            // Move ownership out of the pointer (`q = p`, `f(p)`)
    ACC_FREE             // free() the memory
} AccessKind;

typedef struct {
    BorrowPlace place;
    AccessKind kind;
    bool is_unknown_call; // ACC_MOVE: passed to a function that may do anything with it
    bool is_plain_data;   // ACC_BORROW_MUT: lent to a function, and there are no pointers in it
    bool frees_nothing;   // ACC_BORROW_MUT: only lent to a function that frees no memory
    bool leaves_alive;    // ACC_BORROW_MUT: lent to a function that neither frees nor keeps the pointer
    bool is_reassigned;   // ACC_WRITE: the memory that a pointer pointed to before it was set
    bool is_handoff;      // ACC_READ: a copy of the pointer is handed out, see access_pointer_handoff
    bool ends_with_call;  // ACC_READ, ACC_BORROW_SHARED: only lent to calls that keep nothing of it
    char name[96];
} Access;

typedef struct {
    Access *items;   // Grows with realloc; the owner frees it
    int count;
    int cap;
} AccessList;

// How a slot holds a loan. A pointer that a function returned is a guess, going by types.
typedef enum {
    HOLD_ANY,                // It may point into the borrowed memory, or to what that leads to
    HOLD_CERTAIN,            // Not only as the result of an unknown function
    HOLD_INTO,               // It, or a pointer stored where it points, may point into that memory itself
    HOLD_DIRECT,             // The function borrowed the memory itself, and did not get the pointer from a call
    HOLD_LOADED,             // It may have been read out of the borrowed memory, or out of what that leads to
    HOLD_CLASSES
} LoanClass;

// What is done with the address in a temporary, such as `&x` in `f(&x)`: a set of these
enum {
    TEMP_COMPARED = 1,       // Compared with another pointer
    TEMP_READ = 2,           // Passed to a function that only reads through it
    TEMP_LENT = 4,           // Passed to a function that frees nothing
    TEMP_OTHER = 8,
    TEMP_KEPT = 16           // Passed to a function that may keep it, or return it
};

// Only lent to calls, which keep nothing of it: the borrow ends with them
static bool ends_with_calls(uint8_t use) {
    return use && !(use & (TEMP_COMPARED | TEMP_OTHER | TEMP_KEPT));
}

typedef struct {
    const MirBody *body;
    const SlotTable *t;
    DiagEngine *diag;
    const ResultFlows *flows;
    uint8_t *temp_use;        // Per local: how it is used, if it is a temporary
    uint32_t n_slots;
    uint32_t n_blocks;
    uint32_t n_loans;
    // A loan set has a part of `cw` words for each LoanClass, with a bit for each loan
    uint32_t cw;
    uint32_t lw;              // 64-bit words per loan set
    uint32_t sw;              // 64-bit words per slot set
    uint64_t *slot_sets;      // [5][sw]: working slot sets, see SCRATCH_*
    Loan *loans;
    int32_t **loan_at;        // [block][stmt]: the loan the statement creates, or -1
    uint32_t *borrow_src;     // Per local: the slot a borrow temp copied, else NO_SLOT
    uint32_t *row;            // Per slot: its row in the sets below, or NO_SLOT if it never holds a loan
    uint32_t n_rows;
    uint64_t *untracked;      // [lw]: what holds() gives for a slot without a row, cleared each time
    uint64_t *hold_in;        // [block][row][lw]: loans each slot may hold at block entry
    uint64_t **live_after;    // [block][stmt][sw]: slots live after each statement
    uint64_t *cur;            // [row][lw]: holds while walking a block
    uint64_t *scratch;        // [lw]
    bool *has_deref_loan;     // Per slot: some loan is on the memory that it points to
    bool *loan_reported;
    bool stmt_reported;
} BorrowCk;

static inline void bit_clear(uint64_t *set, uint32_t i) { set[i / 64] &= ~((uint64_t)1 << (i % 64)); }

// The loans `slot` may hold in the set of rows `base`. A slot without a row holds none: it
// gets a row of zeros, and what is written to it is lost.
static uint64_t *holds(const BorrowCk *bc, uint64_t *base, uint32_t slot) {
    uint32_t row = bc->row[slot];
    if (row == NO_SLOT) {
        memset(bc->untracked, 0, bc->lw * sizeof(uint64_t));
        return bc->untracked;
    }
    return base + (size_t)row * bc->lw;
}

// Whether slot `s` may hold a loan: not an integer narrower than a pointer, nor a floating
// value, which cannot hold an address. The borrow checker's sets have a row only for the
// others, which in an interpreter's loop are a fifth of them.
static bool may_hold_loans(const MirBody *body, const SlotTable *t, uint32_t s) {
    if (s >= t->n_locals) return true;   // A pointer field
    const HirType *ty = body->locals[s].type;
    if (!ty) return true;
    switch (ty->kind) {
        case HIR_TY_BOOL: case HIR_TY_CHAR: case HIR_TY_SHORT: case HIR_TY_INT:
            return ty->size >= 8;
        case HIR_TY_FLOAT: case HIR_TY_DOUBLE: case HIR_TY_LONG_DOUBLE:
            return false;
        default:
            return true;
    }
}

static bool holds_loan(const BorrowCk *bc, uint32_t slot, uint32_t loan, LoanClass how) {
    return bit_get(holds(bc, bc->cur, slot) + how * bc->cw, loan);
}

// `*tmp` where `tmp` is a borrow temp really means `*s.buf`: key on the slot it copied
static bool may_hold_pointer(const HirType *ty);
static uint32_t deref_key(const BorrowCk *bc, MirLocalId local) {
    if (local < bc->t->n_locals && bc->borrow_src[local] != NO_SLOT) return bc->borrow_src[local];
    return local;
}

// ".inner.x": the field path inside `ty` to the field of type `want` at byte offset `off`
bool mir_field_path(const HirType *ty, size_t off, const HirType *want, char *buf, size_t cap) {
    if (!ty || ty->kind != HIR_TY_STRUCT || !ty->struct_def) return false;
    const HirStructDef *def = ty->struct_def;
    for (int i = 0; i < def->field_count; i++) {
        const HirField *f = &def->fields[i];
        size_t size = f->type ? f->type->size : 0;
        if (off < f->offset || off >= f->offset + (size ? size : 1)) continue;
        if (f->name && f->offset == off && f->type == want) {
            snprintf(buf, cap, ".%s", f->name);
            return true;
        }
        char sub[96];
        if (mir_field_path(f->type, off - f->offset, want, sub, sizeof(sub))) {
            snprintf(buf, cap, "%s%s%s", f->name ? "." : "", f->name ? f->name : "", sub);
            return true;
        }
    }
    return false;
}

static void place_display_name(const BorrowCk *bc, MirPlace p, char *buf, size_t cap) {
    const char *base = bc->body->locals[p.local].name;
    if (p.deref) {
        uint32_t key = deref_key(bc, p.local);
        const char *kn = slot_name(bc->body, bc->t, key);
        const HirType *ptr = bc->body->locals[p.local].type;
        char path[96];
        if (p.field && ptr && ptr->kind == HIR_TY_POINTER &&
            mir_field_path(ptr->pointee, p.field->offset, p.field->type, path, sizeof(path))) {
            snprintf(buf, cap, "%s->%s", kn, path + 1);   // Without the first `.`
        } else if (p.field) {
            snprintf(buf, cap, "%s->%s", kn, p.field->name);
        } else {
            snprintf(buf, cap, "*%s", kn);
        }
    } else if (p.field) {
        uint32_t s = slot_of_place(bc->t, p);
        char path[96];
        if (s != NO_SLOT) {
            snprintf(buf, cap, "%s", slot_name(bc->body, bc->t, s));
        } else if (mir_field_path(bc->body->locals[p.local].type, p.field->offset, p.field->type,
                              path, sizeof(path))) {
            snprintf(buf, cap, "%s%s", base, path);
        } else {
            snprintf(buf, cap, "%s.%s", base, p.field->name);
        }
    } else {
        snprintf(buf, cap, "%s", base);
    }
}

// The memory a place names
static BorrowPlace borrow_place_of(const BorrowCk *bc, MirPlace p) {
    if (p.deref && !p.field) return (BorrowPlace){ .deref = true, .key = deref_key(bc, p.local) };
    if (p.field) {
        size_t size = p.field->type ? p.field->type->size : 1;
        return (BorrowPlace){ .deref = p.deref, .key = p.deref ? deref_key(bc, p.local) : p.local,
                              .lo = p.field->offset, .hi = p.field->offset + (size ? size : 1) };
    }
    return (BorrowPlace){ .key = p.local, .lo = 0, .hi = SIZE_MAX };
}

static bool places_overlap(BorrowPlace a, BorrowPlace b) {
    if (a.deref != b.deref || a.key != b.key) return false;
    return a.hi == 0 || b.hi == 0 || (a.lo < b.hi && b.lo < a.hi);
}

static bool only_reads_arg(const ResultFlows *flows, const MirRvalue *call, int a);

// Whether `call` may keep the pointer in argument `a` after it returns, or return a pointer
// into what it points to, or into what that leads to: `first(&v)` may return `v.data`
static bool call_may_keep(const ResultFlows *flows, const MirRvalue *call, int a) {
    if (call->call.has_varargs && a >= call->call.fixed_arg_count) return true;
    ArgUse use = arg_use(flows, call, a);
    if (use.kept || use.numbered) return true;
    if (!may_hold_pointer(call->call.result_type)) return false;
    const ResultFlow *flow = find_flow(flows, call);
    return flow ? use.returned || (a < 64 && (flow->reached >> a & 1)) || flow->is_loaded : true;
}

static void add_temp_use(BorrowCk *bc, MirOperand op, uint8_t use) {
    if (op.kind == MIR_OP_COPY) bc->temp_use[op.place.local] |= op.place.deref || op.place.field ? TEMP_OTHER : use;
}

// Marks the locals that `it` uses, other than by being set, as used in other ways
static void other_temp_uses(BorrowCk *bc, MirUses it) {
    for (MirUse u; mir_next_use(&it, &u);) {
        if (u.kind != MIR_USE_SET) bc->temp_use[u.local] |= TEMP_OTHER;
    }
}

static void find_temp_uses(BorrowCk *bc) {
    for (uint32_t b = 0; b < bc->n_blocks; b++) {
        const MirBasicBlock *bb = &bc->body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            const MirRvalue *rhs = &st->assign.rhs;
            bool is_plain = st->kind == MIR_STMT_ASSIGN && !st->assign.lhs.deref;
            if (is_plain && rhs->kind == MIR_RV_BINARY &&
                (rhs->binary.op == TOKEN_EQUAL_EQUAL || rhs->binary.op == TOKEN_BANG_EQUAL)) {
                add_temp_use(bc, rhs->binary.lhs, TEMP_COMPARED);
                add_temp_use(bc, rhs->binary.rhs, TEMP_COMPARED);
            } else if (is_plain && rhs->kind == MIR_RV_CALL && !rhs->call.is_indirect) {
                uint8_t lent = frees_nothing(bc->flows, rhs) ? TEMP_LENT : TEMP_OTHER;
                for (int a = 0; a < rhs->call.arg_count; a++) {
                    uint8_t use = only_reads_arg(bc->flows, rhs, a) ? TEMP_READ : lent;
                    add_temp_use(bc, rhs->call.args[a], call_may_keep(bc->flows, rhs, a) ? use | TEMP_KEPT : use);
                }
            } else {
                other_temp_uses(bc, mir_stmt_uses(st));
            }
        }
        other_temp_uses(bc, mir_terminator_uses(&bb->terminator));
    }
    for (uint32_t l = 0; l < bc->t->n_locals; l++) {
        if (!bc->body->locals[l].is_temp) bc->temp_use[l] = TEMP_OTHER;
    }
}

// How the address that `st` takes is used, with TEMP_KEPT
static uint8_t address_use_all(const BorrowCk *bc, const MirStmt *st) {
    MirPlace lhs = st->assign.lhs;
    return lhs.deref || lhs.field ? TEMP_OTHER : bc->temp_use[lhs.local];
}

// The same without TEMP_KEPT
static uint8_t address_use(const BorrowCk *bc, const MirStmt *st) {
    return address_use_all(bc, st) & ~TEMP_KEPT;
}

// The loan a statement creates, if any
static bool stmt_creates_loan(const BorrowCk *bc, const MirStmt *st, Loan *out) {
    if (st->kind != MIR_STMT_ASSIGN) return false;
    MirRvalue rhs = st->assign.rhs;
    HirType *dst_ty = mir_place_type(bc->body, st->assign.lhs);
    memset(out, 0, sizeof(*out));
    out->span = st->span;

    if (rhs.kind == MIR_RV_REF) {
        MirPlace p = rhs.ref_place;
        if (!p.deref) {
            HirType *ty = mir_place_type(bc->body, p);
            if (ty && ty->kind == HIR_TY_ARRAY) return false;  // Array decay: elements untracked
        }
        out->place = borrow_place_of(bc, p);
        if (address_use(bc, st) == TEMP_COMPARED) return false;   // `if (p != &x)` borrows nothing
        out->mut = !type_is_ptr_to_const(dst_ty) && address_use(bc, st) != TEMP_READ;
        place_display_name(bc, p, out->name, sizeof(out->name));
        return true;
    }
    if (rhs.kind == MIR_RV_CAST && rhs.cast_from.kind == MIR_OP_COPY &&
        rhs.cast_from.type && rhs.cast_from.type->kind == HIR_TY_POINTER &&
        !type_is_ptr_to_const(rhs.cast_from.type) && type_is_ptr_to_const(dst_ty)) {
        uint32_t s = slot_of_place(bc->t, rhs.cast_from.place);
        if (s == NO_SLOT) return false;
        out->place = (BorrowPlace){ .deref = true, .key = s };
        out->mut = false;
        snprintf(out->name, sizeof(out->name), "*%s", slot_name(bc->body, bc->t, s));
        return true;
    }
    return false;
}

// ---- Liveness of slots (backward) ----

static void use_operand(const BorrowCk *bc, uint64_t *set, MirOperand op) {
    if (op.kind != MIR_OP_COPY) return;
    uint32_t s = op.place.deref ? op.place.local : slot_of_place(bc->t, op.place);
    bit_set(set, s != NO_SLOT ? s : op.place.local);
    uint32_t lo, hi;
    if (place_field_slots(bc->t, op.place, op.type, &lo, &hi)) {
        for (uint32_t f = lo; f < hi; f++) bit_set(set, f);
    }
}

static void stmt_uses(const BorrowCk *bc, const MirStmt *st, uint64_t *set) {
    if (st->kind != MIR_STMT_ASSIGN) return;
    MirPlace lhs = st->assign.lhs;
    MirRvalue rhs = st->assign.rhs;
    if (lhs.deref) bit_set(set, lhs.local);
    switch (rhs.kind) {
        case MIR_RV_USE:      use_operand(bc, set, rhs.use); break;
        case MIR_RV_REF:      if (rhs.ref_place.deref) bit_set(set, rhs.ref_place.local); break;
        case MIR_RV_UNARY:    use_operand(bc, set, rhs.unary.operand); break;
        case MIR_RV_CAST:     use_operand(bc, set, rhs.cast_from); break;
        case MIR_RV_VA_START:
        case MIR_RV_VA_ARG:   use_operand(bc, set, rhs.va_ap); break;
        case MIR_RV_GLOBAL_ADDR:
        case MIR_RV_FUNC_ADDR:
        case MIR_RV_ZERO:     break;
        case MIR_RV_BINARY:
            use_operand(bc, set, rhs.binary.lhs);
            use_operand(bc, set, rhs.binary.rhs);
            break;
        case MIR_RV_CALL:
            if (rhs.call.is_indirect) bit_set(set, rhs.call.callee);
            for (int a = 0; a < rhs.call.arg_count; a++) use_operand(bc, set, rhs.call.args[a]);
            break;
    }
}

static void term_uses(const BorrowCk *bc, const MirTerminator *term, uint64_t *set) {
    if (term->kind == MIR_TERM_SWITCH_INT) use_operand(bc, set, term->switch_int.cond);
    if (term->kind == MIR_TERM_RETURN && term->has_return_val) use_operand(bc, set, term->return_val);
}

// Slots a statement overwrites completely
static void stmt_defs(const BorrowCk *bc, const MirStmt *st, uint64_t *set) {
    if (st->kind == MIR_STMT_STORAGE_DEAD) {
        MirLocalId l = st->dead_local;
        if (l >= bc->t->n_locals) return;
        bit_set(set, l);
        for (uint32_t i = 0; i < bc->t->count[l]; i++) bit_set(set, bc->t->first[l] + i);
        return;
    }
    if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref) return;
    MirPlace lhs = st->assign.lhs;
    uint32_t s = slot_of_place(bc->t, lhs);
    if (s != NO_SLOT) bit_set(set, s);
    uint32_t lo, hi;
    if (place_field_slots(bc->t, lhs, mir_place_type(bc->body, lhs), &lo, &hi)) {
        for (uint32_t f = lo; f < hi; f++) bit_set(set, f);
    }
}

static int block_succs(const MirBasicBlock *bb, MirBlockId succs[2]) {
    int n = 0;
    if (bb->terminator.kind == MIR_TERM_GOTO) {
        succs[n++] = bb->terminator.goto_target;
    } else if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
        succs[n++] = bb->terminator.switch_int.then_bb;
        succs[n++] = bb->terminator.switch_int.else_bb;
    }
    return n;
}

// The working slot sets of BorrowCk's `slot_sets` that each function uses
enum { SCRATCH_LIVE, SCRATCH_LIVE_DEFS, SCRATCH_USES, SCRATCH_DEFS, SCRATCH_HOLDERS };
#define SCRATCH(bc, k) ((bc)->slot_sets + (size_t)(k) * (bc)->sw)

static bool stmt_is_noreturn(const MirStmt *st);

static void compute_liveness(BorrowCk *bc) {
    uint32_t sw = bc->sw, nb = bc->n_blocks;
    uint64_t *live_in = xcalloc((size_t)nb * sw, sizeof(uint64_t));
    uint64_t *live = SCRATCH(bc, SCRATCH_LIVE), *defs = SCRATCH(bc, SCRATCH_LIVE_DEFS);
    size_t set_size = sw * sizeof(uint64_t);

    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t bi = nb; bi-- > 0;) {
            const MirBasicBlock *bb = &bc->body->blocks[bi];
            memset(live, 0, set_size);
            MirBlockId succs[2];
            int n = block_succs(bb, succs);
            for (int k = 0; k < n; k++) {
                for (uint32_t w = 0; w < sw; w++) live[w] |= live_in[(size_t)succs[k] * sw + w];
            }
            term_uses(bc, &bb->terminator, live);
            for (int i = bb->stmt_count; i-- > 0;) {
                // Nothing after `die(&g, "...")` or `exit(1)` runs
                if (stmt_is_noreturn(&bb->stmts[i])) memset(live, 0, set_size);
                memcpy(bc->live_after[bi] + (size_t)i * sw, live, set_size);
                memset(defs, 0, set_size);
                stmt_defs(bc, &bb->stmts[i], defs);
                for (uint32_t w = 0; w < sw; w++) live[w] &= ~defs[w];
                stmt_uses(bc, &bb->stmts[i], live);
            }
            if (memcmp(live, live_in + (size_t)bi * sw, set_size) != 0) {
                memcpy(live_in + (size_t)bi * sw, live, set_size);
                changed = true;
            }
        }
    }
    free(live_in);
}

// ---- Which loans each slot may hold (forward) ----

static void holds_add_classes(const BorrowCk *bc, uint64_t *H, MirOperand op, uint64_t *acc, const bool *gives) {
    if (op.kind != MIR_OP_COPY) return;
    uint32_t s = op.place.deref ? op.place.local : slot_of_place(bc->t, op.place);
    if (s == NO_SLOT) return;
    const uint64_t *src = holds(bc, H, s);
    for (uint32_t w = 0; w < bc->lw; w++) {
        if (gives[w / bc->cw]) acc[w] |= src[w];
    }
    // `e = *d`, `e = d->next`: a pointer read through the borrowing pointer
    if (op.place.deref && gives[HOLD_LOADED]) {
        for (uint32_t w = 0; w < bc->cw; w++) acc[HOLD_LOADED * bc->cw + w] |= src[HOLD_ANY * bc->cw + w];
    }
}

static void holds_add_operand(const BorrowCk *bc, uint64_t *H, MirOperand op, uint64_t *acc) {
    static const bool all[HOLD_CLASSES] = { true, true, true, true, true };
    holds_add_classes(bc, H, op, acc, all);
}

static const HirType *pointed_to(const HirType *ty) {
    return !ty ? NULL : ty->kind == HIR_TY_POINTER ? ty->pointee : ty->kind == HIR_TY_ARRAY ? ty->array.elem : NULL;
}

// Whether a pointer to `inner` may point into a value of type `outer`: to a member of it,
// or to a struct that starts with it. NULL and `void` are anything, as is a `char` buffer.
static bool may_be_inside(const HirType *inner, const HirType *outer, int depth) {
    if (!inner || !outer || depth > 8 || inner->kind == HIR_TY_VOID || outer->kind == HIR_TY_VOID ||
        outer->kind == HIR_TY_CHAR) return true;
    if (outer->kind == HIR_TY_ARRAY) return may_be_inside(inner, outer->array.elem, depth + 1);
    if (inner->kind == HIR_TY_ARRAY) return may_be_inside(inner->array.elem, outer, depth + 1);
    if (outer->kind == HIR_TY_STRUCT) {
        const HirStructDef *def = outer->struct_def;
        if (!def || def->field_count == 0 || (inner->kind == HIR_TY_STRUCT && inner->struct_def == def)) return true;
        for (int i = 0; i < def->field_count; i++) {
            if (may_be_inside(inner, def->fields[i].type, depth + 1)) return true;
        }
    }
    if (inner->kind == HIR_TY_STRUCT) {
        // A struct with the same start, as `struct sockaddr` is to `struct sockaddr_in`: its first
        // member may be where a member at offset 0 is
        const HirStructDef *def = inner->struct_def, *odef = outer->struct_def;
        if (!def || def->field_count == 0) return outer->kind == HIR_TY_STRUCT;
        if (outer->kind != HIR_TY_STRUCT || !odef) return false;
        for (int i = 0; i < odef->field_count && odef->fields[i].offset == 0; i++) {
            if (may_be_inside(def->fields[0].type, odef->fields[i].type, depth + 1)) return true;
        }
        return false;
    }
    return inner->kind == outer->kind;
}

static bool is_byte_type(const HirType *ty) {
    return ty && (ty->kind == HIR_TY_CHAR || ty->kind == HIR_TY_VOID);
}

// Whether memory of type `holder`, or memory it leads to, may keep the address of a value of
// type `target`, going by types: what an unknown function may have stored where its result
// points. A `void *` or `char *` member holds anything only for a `void *` or `char *`
// argument: `list = list_prepend(list, data)` may keep `data`, but
// `v = get_value(doc, path, &err)` does not keep the address of `err`, a `struct err`. A
// `void` result and a struct without a body may hold anything. `seen` has the structs that
// pointers have led to, `depth` of them.
#define MAX_STORE_DEPTH 8

static bool may_store_address_in(const HirType *holder, const HirType *target, const HirStructDef **seen, int depth) {
    if (!holder || !target) return depth == 0;
    switch (holder->kind) {
        case HIR_TY_VOID:
            return depth == 0;
        case HIR_TY_ARRAY:
            return may_store_address_in(holder->array.elem, target, seen, depth);
        case HIR_TY_STRUCT: {
            const HirStructDef *def = holder->struct_def;
            if (!def || def->field_count == 0) return true;
            for (int i = 0; i < def->field_count; i++) {
                if (may_store_address_in(def->fields[i].type, target, seen, depth)) return true;
            }
            return false;
        }
        case HIR_TY_POINTER: {
            const HirType *to = holder->pointee;
            if (!to || to->kind == HIR_TY_FUNC) return false;
            if (is_byte_type(to)) return is_byte_type(target);
            if (may_be_inside(to, target, 0)) return true;
            if (to->kind != HIR_TY_STRUCT) return may_store_address_in(to, target, seen, depth);
            // `doc->root->next`: a struct already looked at adds nothing
            for (int k = 0; k < depth; k++) {
                if (seen[k] == to->struct_def) return false;
            }
            if (depth == MAX_STORE_DEPTH) return true;
            seen[depth] = to->struct_def;
            return may_store_address_in(to, target, seen, depth + 1);
        }
        default:
            return false;
    }
}

static bool may_store_address(const HirType *holder, const HirType *target) {
    const HirStructDef *seen[MAX_STORE_DEPTH];
    return may_store_address_in(holder, target, seen, 0);
}

static void holds_transfer(const BorrowCk *bc, uint64_t *H, const MirStmt *st, int32_t loan) {
    const SlotTable *t = bc->t;
    uint32_t lw = bc->lw;
    if (st->kind == MIR_STMT_STORAGE_DEAD) {
        MirLocalId l = st->dead_local;
        if (l >= t->n_locals) return;
        memset(holds(bc, H, l), 0, lw * sizeof(uint64_t));
        for (uint32_t i = 0; i < t->count[l]; i++) {
            memset(holds(bc, H, t->first[l] + i), 0, lw * sizeof(uint64_t));
        }
        return;
    }
    if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref) return;
    MirPlace lhs = st->assign.lhs;
    MirRvalue rhs = st->assign.rhs;

    uint32_t dlo, dhi, slo, shi;
    if (place_field_slots(t, lhs, mir_place_type(bc->body, lhs), &dlo, &dhi)) {
        if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
            place_field_slots(t, rhs.use.place, rhs.use.type, &slo, &shi) && shi - slo == dhi - dlo) {
            if (slo != dlo) {
                for (uint32_t i = 0; i < dhi - dlo; i++) {
                    memmove(holds(bc, H, dlo + i), holds(bc, H, slo + i), lw * sizeof(uint64_t));
                }
            }
        } else {
            for (uint32_t i = dlo; i < dhi; i++) memset(holds(bc, H, i), 0, lw * sizeof(uint64_t));
        }
        return;
    }

    uint32_t dst = slot_of_place(t, lhs);
    if (dst == NO_SLOT) return;
    uint64_t *acc = bc->scratch;
    memset(acc, 0, lw * sizeof(uint64_t));
    if (loan >= 0) {
        for (int c = 0; c < HOLD_LOADED; c++) bit_set(acc + c * bc->cw, (uint32_t)loan);
    }
    // Only pointers carry borrows: `int v = *p` does not keep `p`'s loans alive
    HirType *dst_ty = mir_place_type(bc->body, lhs);
    if (!dst_ty || dst_ty->kind != HIR_TY_POINTER) rhs.kind = MIR_RV_VA_START;
    switch (rhs.kind) {
        case MIR_RV_REF:
            // A reborrow `&*p` keeps whatever `p` borrows alive too
            if (rhs.ref_place.deref) {
                const uint64_t *src = holds(bc, H, rhs.ref_place.local);
                for (uint32_t w = 0; w < lw; w++) acc[w] |= src[w];
            }
            break;
        case MIR_RV_USE:    holds_add_operand(bc, H, rhs.use, acc); break;
        case MIR_RV_CAST:   holds_add_operand(bc, H, rhs.cast_from, acc); break;
        case MIR_RV_UNARY:  holds_add_operand(bc, H, rhs.unary.operand, acc); break;
        case MIR_RV_BINARY:
            holds_add_operand(bc, H, rhs.binary.lhs, acc);
            holds_add_operand(bc, H, rhs.binary.rhs, acc);
            break;
        case MIR_RV_CALL:
            // Like Rust's lifetime elision: a returned pointer may borrow from any pointer
            // argument. A function pointer borrows nothing. (`dst_ty` is a pointer here.)
            if (!dst_ty || (dst_ty->pointee && dst_ty->pointee->kind == HIR_TY_FUNC)) break;
            for (int a = 0; a < rhs.call.arg_count; a++) {
                // `strdup(p)` is known to be new memory
                const ResultFlow *flow = find_flow(bc->flows, &rhs);
                bool returned = arg_use(bc->flows, &rhs, a).returned;
                bool is_held = flow && a < 64 ? (flow->reached | flow->params) >> a & 1 : returned;
                is_held = is_held && !cannot_point_into(dst_ty, rhs.call.args[a].type);
                // It may also be in memory that the result points to: `parser = new_parser(&config)`,
                // also where the result cannot point into it: `opts = add_flag(opts, &flag)`
                bool is_kept = arg_use(bc->flows, &rhs, a).kept || (!flow && find_borrowing_libc(&rhs) < 0);
                bool is_captured = is_kept && (flow ? may_hold_pointer(dst_ty->pointee) || flow->is_loaded
                                                    : may_store_address(dst_ty->pointee, pointed_to(rhs.call.args[a].type)));
                if (!is_held && !(is_captured && !flow)) continue;
                bool gives[HOLD_CLASSES] = {
                    [HOLD_ANY] = true,
                    [HOLD_CERTAIN] = !is_unknown_call(bc->flows, &rhs),
                    [HOLD_INTO] = is_captured ||
                                  (returned && may_be_inside(dst_ty->pointee, pointed_to(rhs.call.args[a].type), 0)),
                    [HOLD_LOADED] = true,
                };
                holds_add_classes(bc, H, rhs.call.args[a], acc, gives);
                // `e = first(d)` may be a pointer that was stored in the borrowed memory
                MirOperand arg = rhs.call.args[a];
                uint32_t as = arg.kind != MIR_OP_COPY ? NO_SLOT : arg.place.deref ? arg.place.local : slot_of_place(t, arg.place);
                if (as != NO_SLOT) {
                    const uint64_t *src = holds(bc, H, as);
                    for (uint32_t w = 0; w < bc->cw; w++) acc[HOLD_LOADED * bc->cw + w] |= src[HOLD_ANY * bc->cw + w];
                }
            }
            break;
        default:
            break;
    }
    memcpy(holds(bc, H, dst), acc, lw * sizeof(uint64_t));

    // `p = &curr->next; curr = *p;`: `*curr` names other memory now, and `p` still points into
    // the old one. If `curr` owned that, borrow_check_stmt has reported the assignment.
    if (!bc->has_deref_loan[dst]) return;
    for (uint32_t l = 0; l < bc->n_loans; l++) {
        if (!bc->loans[l].place.deref || bc->loans[l].place.key != dst) continue;
        for (uint32_t s = 0; s < bc->n_slots; s++) {
            for (int c = 0; c < HOLD_CLASSES; c++) bit_clear(holds(bc, H, s) + c * bc->cw, l);
        }
    }
}

static void compute_holds(BorrowCk *bc) {
    uint32_t nb = bc->n_blocks;
    size_t block_words = (size_t)bc->n_rows * bc->lw;
    uint64_t *H = xmalloc(block_words * sizeof(uint64_t));
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t b = 0; b < nb; b++) {
            const MirBasicBlock *bb = &bc->body->blocks[b];
            memcpy(H, bc->hold_in + b * block_words, block_words * sizeof(uint64_t));
            for (int i = 0; i < bb->stmt_count; i++) {
                holds_transfer(bc, H, &bb->stmts[i], bc->loan_at[b][i]);
            }
            MirBlockId succs[2];
            int n = block_succs(bb, succs);
            for (int k = 0; k < n; k++) {
                uint64_t *in = bc->hold_in + succs[k] * block_words;
                for (size_t w = 0; w < block_words; w++) {
                    uint64_t merged = in[w] | H[w];
                    if (merged != in[w]) {
                        in[w] = merged;
                        changed = true;
                    }
                }
            }
        }
    }
    free(H);
}

static BorrowCk *borrow_ck_new(const MirBody *body, const SlotTable *t, const ResultFlows *flows, DiagEngine *diag) {
    BorrowCk *bc = xcalloc(1, sizeof(BorrowCk));
    bc->body = body;
    bc->t = t;
    bc->flows = flows;
    bc->diag = diag;
    bc->n_slots = t->n_slots;
    bc->n_blocks = body->block_count;
    bc->sw = (t->n_slots + 63) / 64;
    bc->slot_sets = xcalloc((size_t)bc->sw * 5 + 1, sizeof(uint64_t));

    bc->temp_use = xcalloc((size_t)t->n_locals + 1, sizeof(uint8_t));
    find_temp_uses(bc);
    bc->borrow_src = xmalloc(sizeof(uint32_t) * t->n_locals);
    for (uint32_t l = 0; l < t->n_locals; l++) bc->borrow_src[l] = NO_SLOT;

    uint32_t cap = 16;
    bc->loans = xmalloc(sizeof(Loan) * cap);
    bc->loan_at = xcalloc(bc->n_blocks, sizeof(int32_t *));
    bc->live_after = xcalloc(bc->n_blocks, sizeof(uint64_t *));
    for (uint32_t b = 0; b < bc->n_blocks; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        int n = bb->stmt_count;
        bc->loan_at[b] = xmalloc(sizeof(int32_t) * (n ? n : 1));
        bc->live_after[b] = xcalloc((size_t)(n ? n : 1) * bc->sw, sizeof(uint64_t));
        for (int i = 0; i < n; i++) {
            const MirStmt *st = &bb->stmts[i];
            // Borrow temps (`_b = s.buf` for `*s.buf`) are assigned exactly once
            if (st->kind == MIR_STMT_ASSIGN && !st->assign.lhs.deref && !st->assign.lhs.field &&
                st->assign.lhs.local < t->n_locals && body->locals[st->assign.lhs.local].is_borrow &&
                st->assign.rhs.kind == MIR_RV_USE && st->assign.rhs.use.kind == MIR_OP_COPY) {
                bc->borrow_src[st->assign.lhs.local] = slot_of_place(t, st->assign.rhs.use.place);
            }
        }
    }
    for (uint32_t b = 0; b < bc->n_blocks; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            Loan loan;
            bc->loan_at[b][i] = -1;
            if (stmt_creates_loan(bc, &bb->stmts[i], &loan)) {
                if (bc->n_loans == cap) {
                    cap *= 2;
                    bc->loans = xrealloc(bc->loans, sizeof(Loan) * cap);
                }
                bc->loan_at[b][i] = (int32_t)bc->n_loans;
                bc->loans[bc->n_loans++] = loan;
            }
        }
    }

    bc->cw = (bc->n_loans + 63) / 64;
    if (bc->cw == 0) bc->cw = 1;
    bc->lw = HOLD_CLASSES * bc->cw;
    bc->has_deref_loan = xcalloc(bc->n_slots ? bc->n_slots : 1, sizeof(bool));
    for (uint32_t l = 0; l < bc->n_loans; l++) {
        if (bc->loans[l].place.deref && bc->loans[l].place.key < bc->n_slots) {
            bc->has_deref_loan[bc->loans[l].place.key] = true;
        }
    }
    bc->row = xmalloc(((size_t)bc->n_slots + 1) * sizeof(uint32_t));
    for (uint32_t s = 0; s < bc->n_slots; s++) {
        bc->row[s] = may_hold_loans(body, t, s) ? bc->n_rows++ : NO_SLOT;
    }
    bc->untracked = xcalloc(bc->lw, sizeof(uint64_t));
    size_t block_words = (size_t)bc->n_rows * bc->lw;
    bc->hold_in = xcalloc(bc->n_blocks * block_words, sizeof(uint64_t));
    bc->cur = xcalloc(block_words, sizeof(uint64_t));
    bc->scratch = xcalloc(bc->lw, sizeof(uint64_t));
    bc->loan_reported = xcalloc(bc->n_loans ? bc->n_loans : 1, sizeof(bool));

    if (bc->n_loans > 0) {
        compute_liveness(bc);
        compute_holds(bc);
    }
    return bc;
}

static void borrow_ck_free(BorrowCk *bc) {
    for (uint32_t b = 0; b < bc->n_blocks; b++) {
        free(bc->loan_at[b]);
        free(bc->live_after[b]);
    }
    free(bc->loan_at);
    free(bc->live_after);
    free(bc->slot_sets);
    free(bc->borrow_src);
    free(bc->temp_use);
    free(bc->loans);
    free(bc->hold_in);
    free(bc->cur);
    free(bc->row);
    free(bc->untracked);
    free(bc->scratch);
    free(bc->loan_reported);
    free(bc->has_deref_loan);
    free(bc);
}

static void borrow_begin_block(BorrowCk *bc, uint32_t b) {
    size_t block_words = (size_t)bc->n_rows * bc->lw;
    memcpy(bc->cur, bc->hold_in + b * block_words, block_words * sizeof(uint64_t));
}

// ---- Conflict detection ----

static void add_access(AccessList *list, BorrowPlace place, AccessKind kind, const char *name) {
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = xrealloc(list->items, sizeof(Access) * (size_t)list->cap);
        if (!list->items) {
            fprintf(stderr, "Fatal: out of memory in borrow checker\n");
            exit(1);
        }
    }
    Access *a = &list->items[list->count++];
    a->place = place;
    a->kind = kind;
    a->is_unknown_call = a->is_plain_data = a->frees_nothing = a->is_reassigned = false;
    a->leaves_alive = false;
    a->is_handoff = a->ends_with_call = false;
    snprintf(a->name, sizeof(a->name), "%s", name);
}

// Reading an operand reads its memory; for `*p` it also reads the pointer `p` itself
static void access_operand(const BorrowCk *bc, AccessList *list, MirOperand op) {
    if (op.kind != MIR_OP_COPY) return;
    char name[96];
    place_display_name(bc, op.place, name, sizeof(name));
    if (op.place.deref) {
        add_access(list, borrow_place_of(bc, op.place), ACC_READ, name);
        MirPlace ptr = { .local = op.place.local };
        if (bc->borrow_src[op.place.local] == NO_SLOT) {
            add_access(list, borrow_place_of(bc, ptr), ACC_READ, bc->body->locals[op.place.local].name);
        }
    } else {
        add_access(list, borrow_place_of(bc, op.place), ACC_READ, name);
    }
}

// Copying a pointer to `T` (not `const T`) into an owning place hands out mutable access
// to `*p`: a move of an owned pointer, or an implicit mutable reborrow
static void access_pointer_handoff(const BorrowCk *bc, AccessList *list, MirOperand op, bool is_borrow) {
    if (op.kind != MIR_OP_COPY || !op.type || op.type->kind != HIR_TY_POINTER) return;
    uint32_t s = slot_of_place(bc->t, op.place);
    if (s == NO_SLOT) return;
    char name[96];
    snprintf(name, sizeof(name), "%s%s", is_borrow ? "*" : "", slot_name(bc->body, bc->t, s));
    AccessKind kind = is_borrow ? ACC_BORROW_MUT : ACC_MOVE;
    add_access(list, (BorrowPlace){ .deref = true, .key = s }, type_is_ptr_to_const(op.type) ? ACC_READ : kind, name);
    list->items[list->count - 1].is_handoff = true;
}

static void collect_accesses(const BorrowCk *bc, const MirStmt *st, AccessList *list) {
    list->count = 0;
    if (st->kind != MIR_STMT_ASSIGN) return;
    MirPlace lhs = st->assign.lhs;
    MirRvalue rhs = st->assign.rhs;
    char name[96];

    switch (rhs.kind) {
        case MIR_RV_USE:
            access_operand(bc, list, rhs.use);
            if (!(lhs.local < bc->t->n_locals && !lhs.deref && !lhs.field &&
                  bc->body->locals[lhs.local].is_borrow)) {
                access_pointer_handoff(bc, list, rhs.use, false);
            }
            break;
        case MIR_RV_REF: {
            HirType *ty = mir_place_type(bc->body, rhs.ref_place);
            if (!rhs.ref_place.deref && ty && ty->kind == HIR_TY_ARRAY) break;
            uint8_t use = address_use(bc, st);
            if (use == TEMP_COMPARED) break;
            bool mut = !type_is_ptr_to_const(mir_place_type(bc->body, lhs)) && use != TEMP_READ;
            place_display_name(bc, rhs.ref_place, name, sizeof(name));
            add_access(list, borrow_place_of(bc, rhs.ref_place),
                       mut ? ACC_BORROW_MUT : ACC_BORROW_SHARED, name);
            list->items[list->count - 1].frees_nothing = !(use & TEMP_OTHER);
            list->items[list->count - 1].ends_with_call = ends_with_calls(address_use_all(bc, st));
            break;
        }
        case MIR_RV_CAST:
            access_operand(bc, list, rhs.cast_from);
            if (rhs.cast_from.kind == MIR_OP_COPY && type_is_ptr_to_const(mir_place_type(bc->body, lhs)) &&
                !type_is_ptr_to_const(rhs.cast_from.type)) {
                uint32_t s = slot_of_place(bc->t, rhs.cast_from.place);
                if (s != NO_SLOT) {
                    snprintf(name, sizeof(name), "*%s", slot_name(bc->body, bc->t, s));
                    add_access(list, (BorrowPlace){ .deref = true, .key = s }, ACC_BORROW_SHARED, name);
                    list->items[list->count - 1].ends_with_call = ends_with_calls(address_use_all(bc, st));
                }
            }
            break;
        case MIR_RV_UNARY:
            access_operand(bc, list, rhs.unary.operand);
            break;
        case MIR_RV_VA_START:
        case MIR_RV_VA_ARG:
            access_operand(bc, list, rhs.va_ap);
            break;
        case MIR_RV_GLOBAL_ADDR:
        case MIR_RV_FUNC_ADDR:
        case MIR_RV_ZERO:
            break;
        case MIR_RV_BINARY:
            access_operand(bc, list, rhs.binary.lhs);
            access_operand(bc, list, rhs.binary.rhs);
            break;
        case MIR_RV_CALL: {
            bool is_free = strcmp(rhs.call.func_name, "free") == 0;
            if (rhs.call.is_indirect) {
                access_operand(bc, list, (MirOperand){
                    .kind = MIR_OP_COPY, .type = bc->body->locals[rhs.call.callee].type,
                    .place = { .local = rhs.call.callee }
                });
            }
            for (int a = 0; a < rhs.call.arg_count; a++) {
                MirOperand arg = rhs.call.args[a];
                access_operand(bc, list, arg);
                if (is_free && a == 0 && arg.kind == MIR_OP_COPY) {
                    uint32_t s = slot_of_place(bc->t, arg.place);
                    if (s != NO_SLOT) {
                        add_access(list, (BorrowPlace){ .deref = true, .key = s }, ACC_FREE,
                                   slot_name(bc->body, bc->t, s));
                    }
                } else if (!is_free && !(rhs.call.has_varargs && a >= rhs.call.fixed_arg_count)) {
                    int before = list->count;
                    access_pointer_handoff(bc, list, arg, !arg_takes_ownership(&rhs, a));
                    if (list->count > before) {
                        Access *lent = &list->items[before];
                        if (lent->kind == ACC_BORROW_MUT && only_reads_arg(bc->flows, &rhs, a)) lent->kind = ACC_BORROW_SHARED;
                        lent->ends_with_call = !call_may_keep(bc->flows, &rhs, a);
                        lent->frees_nothing = frees_nothing(bc->flows, &rhs);
                        ArgUse au = arg_use(bc->flows, &rhs, a);
                        lent->leaves_alive = !au.kept && !au.freed && !au.numbered;
                        list->items[before].is_unknown_call = is_unknown_call(bc->flows, &rhs);
                        list->items[before].is_plain_data = !may_hold_pointer(pointed_to(arg.type));
                    }
                }
            }
            break;
        }
    }

    // The destination is written last; assigning a pointer also abandons what it points to
    place_display_name(bc, lhs, name, sizeof(name));
    add_access(list, borrow_place_of(bc, lhs), ACC_WRITE, name);
    if (lhs.deref) {
        if (bc->borrow_src[lhs.local] == NO_SLOT) {
            MirPlace ptr = { .local = lhs.local };
            add_access(list, borrow_place_of(bc, ptr), ACC_READ, bc->body->locals[lhs.local].name);
        }
    } else {
        uint32_t s = slot_of_place(bc->t, lhs);
        HirType *ty = mir_place_type(bc->body, lhs);
        if (s != NO_SLOT && ty && ty->kind == HIR_TY_POINTER) {
            add_access(list, (BorrowPlace){ .deref = true, .key = s }, ACC_WRITE, name);
            list->items[list->count - 1].is_reassigned = true;
        }
    }
}

static bool access_conflicts(AccessKind kind, bool loan_mut) {
    if (loan_mut) return true;
    return kind != ACC_READ && kind != ACC_BORROW_SHARED;
}

// The first place after statement `i` of block `b` that uses a slot in `holders`
static bool find_later_use(const BorrowCk *bc, uint32_t b, int i, const uint64_t *holders, Span *out) {
    uint32_t sw = bc->sw;
    bool *seen = xcalloc(bc->n_blocks, sizeof(bool));
    MirBlockId *queue = xmalloc(sizeof(MirBlockId) * (bc->n_blocks + 1));
    int head = 0, tail = 0;
    uint64_t *uses = SCRATCH(bc, SCRATCH_USES);
    bool found = false;
    int start = i + 1;
    uint32_t cur_b = b;

    for (;;) {
        const MirBasicBlock *bb = &bc->body->blocks[cur_b];
        for (int k = start; k < bb->stmt_count && !found; k++) {
            memset(uses, 0, sw * sizeof(uint64_t));
            stmt_uses(bc, &bb->stmts[k], uses);
            for (uint32_t w = 0; w < sw; w++) {
                if (uses[w] & holders[w]) {
                    *out = bb->stmts[k].span;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            memset(uses, 0, sw * sizeof(uint64_t));
            term_uses(bc, &bb->terminator, uses);
            for (uint32_t w = 0; w < sw && !found; w++) {
                if (uses[w] & holders[w]) {
                    *out = bb->terminator.span;
                    found = true;
                }
            }
        }
        if (found) break;
        MirBlockId succs[2];
        int n = block_succs(bb, succs);
        for (int k = 0; k < n; k++) {
            if (!seen[succs[k]]) {
                seen[succs[k]] = true;
                queue[tail++] = succs[k];
            }
        }
        if (head == tail) break;
        cur_b = queue[head++];
        start = 0;
    }
    free(seen);
    free(queue);
    return found;
}

static void report_conflict(BorrowCk *bc, const Access *acc, uint32_t loan_id, Span span,
                            uint32_t b, int i, const uint64_t *holders) {
    const Loan *loan = &bc->loans[loan_id];
    char msg[320], label[200];
    switch (acc->kind) {
        case ACC_READ:
            snprintf(msg, sizeof(msg), "cannot use `%s` because it is mutably borrowed", acc->name);
            snprintf(label, sizeof(label), "use of borrowed `%s`", loan->name);
            break;
        case ACC_WRITE:
            snprintf(msg, sizeof(msg), "cannot assign to `%s` because it is borrowed", acc->name);
            snprintf(label, sizeof(label), "`%s` is assigned to here but it was already borrowed", acc->name);
            break;
        case ACC_BORROW_SHARED:
            snprintf(msg, sizeof(msg),
                     "cannot borrow `%s` as shared because it is also borrowed as mutable", acc->name);
            snprintf(label, sizeof(label), "shared borrow occurs here");
            break;
        case ACC_BORROW_MUT:
            if (loan->mut) {
                snprintf(msg, sizeof(msg), "cannot borrow `%s` as mutable more than once at a time", acc->name);
                snprintf(label, sizeof(label), "second mutable borrow occurs here");
            } else {
                snprintf(msg, sizeof(msg),
                         "cannot borrow `%s` as mutable because it is also borrowed as shared", acc->name);
                snprintf(label, sizeof(label), "mutable borrow occurs here");
            }
            break;
        case ACC_MOVE:
            snprintf(msg, sizeof(msg), "cannot move out of `%s` because `*%s` is borrowed", acc->name, acc->name);
            snprintf(label, sizeof(label), "move out of `%s` occurs here", acc->name);
            break;
        case ACC_FREE:
            snprintf(msg, sizeof(msg), "cannot free `%s` because `*%s` is borrowed", acc->name, acc->name);
            snprintf(label, sizeof(label), "`*%s` is freed here while still borrowed", acc->name);
            break;
    }
    diag_emit(bc->diag, DIAG_ERROR, span, msg, label);
    snprintf(msg, sizeof(msg), "`%s` is borrowed here", loan->name);
    diag_emit(bc->diag, DIAG_NOTE, loan->span, msg,
              loan->mut ? "mutable borrow occurs here" : "shared borrow occurs here");
    Span later;
    if (find_later_use(bc, b, i, holders, &later)) {
        diag_emit(bc->diag, DIAG_NOTE, later, "borrow later used here", "borrow later used here");
    }
    bc->loan_reported[loan_id] = true;
}

// Slots live after statement `i` (minus those it overwrites) that hold loan `l`
static bool loan_holders(const BorrowCk *bc, uint32_t b, int i, const uint64_t *defs,
                         uint32_t l, uint64_t *holders) {
    const uint64_t *live = bc->live_after[b] + (size_t)i * bc->sw;
    bool any = false;
    memset(holders, 0, bc->sw * sizeof(uint64_t));
    for (uint32_t s = 0; s < bc->n_slots; s++) {
        if (bit_get(live, s) && !bit_get(defs, s) && bit_get(holds(bc, bc->cur, s), l)) {
            bit_set(holders, s);
            any = true;
        }
    }
    return any;
}

static bool slot_may_own(const SlotInfo *slots, uint32_t s) {
    return slots[s].prov == PROV_HEAP || slots[s].may_own;
}

// Whether there is a pointer in local variable `place` that may own memory
static bool owns_in(const BorrowCk *bc, const SlotInfo *slots, BorrowPlace place) {
    if (place.deref || place.key >= bc->t->n_locals) return false;
    if (slot_may_own(slots, place.key)) return true;
    for (uint32_t i = 0; i < bc->t->count[place.key]; i++) {
        if (slot_may_own(slots, bc->t->first[place.key] + i)) return true;
    }
    return false;
}

// `text = print(root); clear(root); puts(text);`, where both functions are in other files
// and this one does not own `root`. Whether `text` points into `*root` is a guess, and so is
// whether `clear` frees it. After such a call `root` itself may still be used, so `text` may.
static bool is_harmless_move(const BorrowCk *bc, const Access *acc, const SlotInfo *slots, uint32_t l,
                             const uint64_t *holders) {
    if (!acc->is_unknown_call || slots[acc->place.key].prov != PROV_UNKNOWN) return false;
    for (uint32_t s = 0; s < bc->n_slots; s++) {
        if (bit_get(holders, s) && holds_loan(bc, s, l, HOLD_CERTAIN)) return false;
    }
    return true;
}

// Whether nothing can go wrong when `acc` happens while `holders` have loan `l`
static bool is_harmless_access(const BorrowCk *bc, const Access *acc, const SlotInfo *slots, uint32_t l,
                               const uint64_t *holders) {
    bool is_read = acc->kind == ACC_READ || acc->kind == ACC_BORROW_SHARED;
    // Reading memory that a pointer may change is no danger in C: the reader sees the
    // value as it is then. A copy of a pointer to it, or a `const` view of it, is safe
    // too while only a call has it: `n = count(list)` while `item = &list->first` is in use.
    if ((acc->kind == ACC_READ && !acc->is_handoff) || (is_read && acc->ends_with_call)) return true;
    bool is_lent = acc->kind == ACC_BORROW_MUT && acc->is_plain_data;
    bool may_free = acc->kind == ACC_WRITE && (acc->is_reassigned || owns_in(bc, slots, acc->place));
    if (acc->kind == ACC_BORROW_MUT) {
        bool any_certain = false, any_direct = false, any_loaded = false;
        for (uint32_t s = 0; s < bc->n_slots; s++) {
            if (!bit_get(holders, s)) continue;
            any_certain = any_certain || holds_loan(bc, s, l, HOLD_CERTAIN);
            any_direct = any_direct || holds_loan(bc, s, l, HOLD_DIRECT);
            any_loaded = any_loaded || holds_loan(bc, s, l, HOLD_LOADED);
        }
        // `Node *node = find(table); Node *slot = free_slot(table);`: `node` points into
        // `*table`, and all of that is still there after the second call
        // `sq = &ring->sq; get_entry(ring); tail = sq->tail;`, where `*ring` came from the
        // caller: the call may change `ring->sq`, but frees nothing, so `sq` still points
        // to it. Memory this function owns, or its locals, keep the strict rule.
        bool is_foreign = acc->place.deref && slots[acc->place.key].prov == PROV_UNKNOWN && bc->loans[l].mut;
        if (acc->frees_nothing && (!any_direct || is_foreign)) return true;
        // `strm = &state->strm; gz_init(state); strm->avail_in = 0;`: `gz_init` may free other
        // memory, but neither frees `state` nor keeps it where something else could, so
        // `*state` is still there, and `strm` still points into it. A pointer read out of
        // `*state` before the call, as `buf = *(&state->buf)`, may have been freed by it.
        if (acc->leaves_alive && is_foreign && !any_loaded) return true;
        // `found = lookup(list); list->head = NULL;`, see is_harmless_move: a guess
        if (acc->place.deref && slots[acc->place.key].prov == PROV_UNKNOWN && !any_certain) return true;
    }
    if (!is_read && !is_lent && (acc->kind != ACC_WRITE || may_free)) return false;
    bool all_arguments = true, any_into = false;
    for (uint32_t s = 0; s < bc->n_slots; s++) {
        if (!bit_get(holders, s)) continue;
        any_into = any_into || holds_loan(bc, s, l, HOLD_INTO);
        all_arguments = all_arguments && s < bc->t->n_locals && bc->body->locals[s].is_temp;
    }
    // `f(&c, c.n)`, `f(p, length(p))`: the first argument is only used after that
    if ((is_read || is_lent) && all_arguments) return true;
    // `name = name_of(&item); item.id = 1;`: `name` may come from `item`, but is not in it
    return !is_lent && !any_into;
}

// `free((char *)view)`, where the owner of the memory still has it and would free it again.
// Memory that only a temporary owned, as in `const char *s = malloc(n);`, is not freed twice.
static void check_borrowed_free(BorrowCk *bc, const MirStmt *st, const SlotInfo *slots) {
    if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_CALL) return;
    if (!is_free_call(st->assign.rhs) || st->assign.rhs.call.arg_count < 1) return;
    MirOperand arg = st->assign.rhs.call.args[0];
    if (arg.kind != MIR_OP_COPY || arg.place.deref) return;
    uint32_t s = slot_of_place(bc->t, arg.place);
    if (s == NO_SLOT || slots[s].state != STATE_INIT || slots[s].prov == PROV_HEAP_BORROW) return;
    const uint64_t *held = holds(bc, bc->cur, s);
    for (uint32_t l = 0; l < bc->n_loans; l++) {
        const Loan *loan = &bc->loans[l];
        uint32_t owner = loan->place.key;
        if (!bit_get(held, l) || !loan->place.deref || owner == s || bc->loan_reported[l]) continue;
        if (slots[owner].prov != PROV_HEAP || slots[owner].state != STATE_INIT) continue;
        if (owner < bc->t->n_locals && bc->body->locals[owner].is_temp) continue;
        char msg[320];
        snprintf(msg, sizeof(msg), "cannot free `%s`: it borrows from `%s`, which owns the memory",
                 slot_name(bc->body, bc->t, s), slot_name(bc->body, bc->t, owner));
        diag_emit(bc->diag, DIAG_ERROR, st->span, msg, "free the owner instead");
        bc->loan_reported[l] = true;
        return;
    }
}

// Check statement `i` of block `b` against every loan that is still alive after it,
// then advance the held-loan state past it.
static void borrow_check_stmt(BorrowCk *bc, uint32_t b, int i, const SlotInfo *slots) {
    const MirStmt *st = &bc->body->blocks[b].stmts[i];
    int32_t created = bc->loan_at[b][i];
    if (bc->n_loans == 0) return;

    uint32_t sw = bc->sw;
    uint64_t *defs = SCRATCH(bc, SCRATCH_DEFS), *holders = SCRATCH(bc, SCRATCH_HOLDERS);
    memset(defs, 0, sw * sizeof(uint64_t));
    stmt_defs(bc, st, defs);

    if (st->kind == MIR_STMT_STORAGE_DEAD) {
        // A local (or the allocation an owning pointer frees here) must outlive its borrows
        MirLocalId dead = st->dead_local;
        for (uint32_t l = 0; l < bc->n_loans; l++) {
            const Loan *loan = &bc->loans[l];
            if (bc->loan_reported[l]) continue;
            bool stack = !loan->place.deref && loan->place.key == dead;
            bool heap = loan->place.deref && loan->place.key < bc->n_slots &&
                        slots[loan->place.key].prov == PROV_HEAP &&
                        slots[loan->place.key].state == STATE_INIT && bit_get(defs, loan->place.key);
            if (!stack && !heap) continue;
            if (!loan_holders(bc, b, i, defs, l, holders)) continue;
            if (stack) {
                // Pointers taken straight from `&x` are reported as dangling where they are used
                for (uint32_t s = 0; s < bc->n_slots; s++) {
                    if (bit_get(holders, s) && slots[s].prov == PROV_LOCAL_STACK && slots[s].target_local == dead) {
                        bit_clear(holders, s);
                    }
                }
                bool any = false, is_owner = owns_in(bc, slots, loan->place);
                for (uint32_t s = 0; s < bc->n_slots; s++) {
                    any = any || (bit_get(holders, s) && (is_owner || holds_loan(bc, s, l, HOLD_INTO)));
                }
                if (!any) continue;
            }
            char msg[320], label[200];
            const char *dn = bc->body->locals[dead].name;
            if (stack) {
                snprintf(msg, sizeof(msg), "`%s` does not live long enough", loan->name);
                snprintf(label, sizeof(label), "`%s` goes out of scope here while still borrowed", dn);
            } else {
                const char *pn = slot_name(bc->body, bc->t, loan->place.key);
                snprintf(msg, sizeof(msg), "`*%s` is freed when `%s` goes out of scope, but it is still borrowed",
                         pn, dn);
                snprintf(label, sizeof(label), "`*%s` is dropped here while still borrowed", pn);
            }
            diag_emit(bc->diag, DIAG_ERROR, st->span, msg, label);
            snprintf(msg, sizeof(msg), "`%s` is borrowed here", loan->name);
            diag_emit(bc->diag, DIAG_NOTE, loan->span, msg,
                      loan->mut ? "mutable borrow occurs here" : "shared borrow occurs here");
            Span later;
            if (find_later_use(bc, b, i, holders, &later)) {
                diag_emit(bc->diag, DIAG_NOTE, later, "borrow later used here", "borrow later used here");
            }
            bc->loan_reported[l] = true;
        }
    } else {
        AccessList list = {0};
        collect_accesses(bc, st, &list);
        bool reported = false;
        for (int a = 0; a < list.count && !reported; a++) {
            const Access *acc = &list.items[a];
            for (uint32_t l = 0; l < bc->n_loans && !reported; l++) {
                if ((int32_t)l == created || bc->loan_reported[l]) continue;
                const Loan *loan = &bc->loans[l];
                if (!places_overlap(acc->place, loan->place) || !access_conflicts(acc->kind, loan->mut)) continue;
                // `curr = *p` frees nothing if `curr` does not own what it pointed to
                if (acc->is_reassigned && !slot_may_own(slots, acc->place.key)) continue;
                if (!loan_holders(bc, b, i, defs, l, holders)) continue;
                if (is_harmless_access(bc, acc, slots, l, holders)) continue;
                if (acc->kind == ACC_MOVE && is_harmless_move(bc, acc, slots, l, holders)) continue;
                report_conflict(bc, acc, l, st->span, b, i, holders);
                reported = true;
            }
        }
        free(list.items);
        check_borrowed_free(bc, st, slots);
    }

    holds_transfer(bc, bc->cur, st, created);
}

// ----------------------------------------------------------------------------
// Null checks of global pointers
// ----------------------------------------------------------------------------
//
// `if (log.lock) log.lock(1);` is fine: nothing between the check and the use can change
// `log.lock`. Other threads and signal handlers are not considered.

// `free(g)` leaves `g` alone as well, but `g` must not be used after it
static bool atomic_derefs_arg(const MirRvalue *call, int a);

static bool leaves_globals_alone(const CheckCtx *cx, const MirRvalue *call) {
    if (call->call.atomic_op) {
        // An atomic built-in changes only what its pointers point to, and a global pointer only
        // if that may hold one: `__atomic_fetch_add(&count, 1, ...)` leaves `head` alone
        for (int a = 0; a < call->call.arg_count; a++) {
            const HirType *ty = call->call.args[a].type;
            if (atomic_derefs_arg(call, a) && ty && ty->kind == HIR_TY_POINTER && may_hold_pointer(ty->pointee)) {
                return false;
            }
        }
        return call->call.atomic_op != ATOMIC_FENCE;   // Other threads may have changed them
    }
    return !find_flow(cx->flows, call) && is_quiet_libc(call);
}

static bool has_function_pointer_arg(const MirRvalue *call) {
    for (int a = 0; a < call->call.arg_count; a++) {
        const HirType *ty = call->call.args[a].type;
        if (ty && ty->kind == HIR_TY_POINTER && ty->pointee && ty->pointee->kind == HIR_TY_FUNC) return true;
    }
    return false;
}

// Whether `call`, to a function outside the file, only changes what its pointers point to
static bool is_quiet_outside_call(const GlobalFacts *facts, const MirRvalue *call) {
    return !call->call.is_indirect && !call->call.calls_back && !has_function_pointer_arg(call) &&
           facts_has_name(facts->quiet, facts->n_quiet, call->call.func_name);
}

// The global pointers that `call` may set to null, which does not leave them all alone
static const uint64_t *call_may_null(const GlobalFacts *facts, const MirRvalue *call) {
    int f = facts_callee(facts, call);
    if (f >= 0) return facts->may_null + (size_t)f * facts->words;
    return is_quiet_outside_call(facts, call) ? facts->escaped : facts->outside;
}

// Whether `st` may change the global pointer `ptr` (to null, if more is known)
static bool may_change_global(const CheckCtx *cx, const MirStmt *st, const GlobalPtr *ptr) {
    if (st->kind != MIR_STMT_ASSIGN) return false;
    const GlobalFacts *facts = cx->facts && ptr->id != NO_GLOBAL ? cx->facts : NULL;
    const MirRvalue *call = &st->assign.rhs;
    if (call->kind == MIR_RV_CALL && !leaves_globals_alone(cx, call)) {
        if (!facts || call->call.atomic_op) return true;
        return bit_get(call_may_null(facts, call), ptr->id);
    }
    MirPlace lhs = st->assign.lhs;
    if (!lhs.deref) return false;   // A local
    const HirType *ty = mir_place_type(cx->body, lhs);
    InternedStr symbol = cx->body->locals[lhs.local].global;
    if (symbol) {
        size_t lo = lhs.field ? lhs.field->offset : 0;
        return symbol == ptr->symbol && ptr->offset < lo + (ty ? ty->size : 0) && lo < ptr->offset + 8;
    }
    // Through another pointer, which cannot point to it if its address is not passed on. A
    // number is never stored in a place that holds a pointer.
    if (facts && !bit_get(facts->escaped, ptr->id)) return false;
    return !ty || ty->kind == HIR_TY_POINTER || ty->kind == HIR_TY_STRUCT || ty->kind == HIR_TY_ARRAY;
}

// Whether the pointer that `st` stores in memory may be null
static Nullness stored_null(const CheckCtx *cx, const SlotInfo *slots, const MirStmt *st) {
    const MirRvalue *rhs = &st->assign.rhs;
    SlotInfo value = {0};
    if (rhs->kind == MIR_RV_USE && rhs->use.kind == MIR_OP_COPY && !rhs->use.place.deref) {
        uint32_t s = slot_of_place(cx->t, rhs->use.place);
        if (s != NO_SLOT) value = slots[s];
    }
    // `lhs.local` is a pointer temp, as the destination of the store would be
    null_transfer(cx, slots, &value, st->assign.lhs.local, rhs, st->span);
    return value.null;
}

// After `p->n`, `p` is not null: the program would have stopped
static void mark_dereferenced(const CheckCtx *cx, SlotInfo *slots, MirPlace place, const MirStmt *st) {
    if (!place.deref || place.local >= cx->t->n_locals || cx->is_exposed[place.local]) return;
    if (!st->assign.lhs.deref && st->assign.lhs.local == place.local) return;   // `p = p->next`
    SlotInfo *si = &slots[place.local];
    if (si->state == STATE_INIT && si->null == NULL_NONNULL) si->is_checked = 1;
}

// transfer_stmt, and what `st` does to the global pointers
static void transfer_with_globals(const CheckCtx *cx, SlotInfo *slots, const MirStmt *st) {
    uint32_t set = NO_SLOT;
    Nullness value = NULL_MAYBE;
    if (cx->n_global_ptrs > 0 && st->kind == MIR_STMT_ASSIGN && type_is_pointer(mir_place_type(cx->body, st->assign.lhs))) {
        set = global_ptr_slot(cx, st->assign.lhs);
        if (set != NO_SLOT) value = stored_null(cx, slots, st);
    }
    transfer_stmt(cx, slots, st);
    if (st->kind == MIR_STMT_ASSIGN) {
        const MirRvalue *rhs = &st->assign.rhs;
        MirOperand read = rhs->kind == MIR_RV_USE ? rhs->use : rhs->kind == MIR_RV_CAST ? rhs->cast_from
                          : rhs->kind == MIR_RV_BINARY ? rhs->binary.lhs : (MirOperand){ .kind = MIR_OP_CONST_INT };
        mark_dereferenced(cx, slots, st->assign.lhs, st);
        if (read.kind == MIR_OP_COPY && read.type && read.type->kind != HIR_TY_ARRAY) {
            mark_dereferenced(cx, slots, read.place, st);
        }
    }
    if (cx->n_global_ptrs == 0 || st->kind != MIR_STMT_ASSIGN) return;
    // A call: what it may set to null (`all` of them, if nothing is known), and what a function
    // of this file leaves set, as `init()` does
    const MirRvalue *call = &st->assign.rhs;
    const uint64_t *sets = NULL, *nulls = NULL;
    bool is_call = call->kind == MIR_RV_CALL, all = false;
    if (is_call && !leaves_globals_alone(cx, call)) {
        if (!cx->facts || call->call.atomic_op) all = true;
        else nulls = call_may_null(cx->facts, call);
    }
    if (is_call && cx->facts) {
        int callee = facts_callee(cx->facts, call);
        if (callee >= 0) sets = cx->facts->exit + (size_t)callee * cx->facts->words;
    }
    for (uint32_t k = 0; k < cx->n_global_ptrs; k++) {
        SlotInfo *si = &slots[cx->t->n_slots + k];
        if (si->state == STATE_BOTTOM) continue;
        uint32_t id = cx->global_ptrs[k].id;
        if (cx->t->n_slots + k == set) {
            si->null = value == NULL_NONNULL ? NULL_NONNULL : NULL_MAYBE;
        } else if (si->null == NULL_NONNULL) {
            bool changes = is_call ? all || (nulls && (id == NO_GLOBAL || bit_get(nulls, id)))
                                   : may_change_global(cx, st, &cx->global_ptrs[k]);
            if (changes) si->null = NULL_MAYBE;
        }
        if (sets && id != NO_GLOBAL && bit_get(sets, id)) si->null = NULL_NONNULL;
    }
}

static bool has_union(const HirType *ty) {
    if (ty->kind == HIR_TY_ARRAY) return has_union(ty->array.elem);
    if (ty->kind != HIR_TY_STRUCT) return false;
    if (ty->struct_def->is_union) return true;
    for (int i = 0; i < ty->struct_def->field_count; i++) {
        if (has_union(ty->struct_def->fields[i].type)) return true;
    }
    return false;
}

// Lists the pointers that `body` reads from the global variables of its file, or sets; the
// caller frees them. The reads are those that null_from_global looks at.
static GlobalPtr *find_global_ptrs(const MirBody *body, const HirGlobal *globals, int global_count,
                                   uint32_t *count) {
    size_t stmts = 0;   // Each adds at most two
    for (uint32_t b = 0; b < body->block_count; b++) stmts += (size_t)body->blocks[b].stmt_count;
    uint32_t n = 0;
    GlobalPtr *out = xmalloc((2 * stmts + 1) * sizeof(GlobalPtr));
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            if (bb->stmts[i].kind != MIR_STMT_ASSIGN) continue;
            const MirRvalue *rhs = &bb->stmts[i].assign.rhs;
            MirOperand op = rhs->kind == MIR_RV_USE ? rhs->use : rhs->kind == MIR_RV_CAST ? rhs->cast_from
                            : rhs->kind == MIR_RV_BINARY ? rhs->binary.lhs : (MirOperand){ .kind = MIR_OP_CONST_INT };
            MirPlace places[2];
            int n_places = 0;
            if (op.kind == MIR_OP_COPY && op.place.deref && type_is_pointer(op.type)) places[n_places++] = op.place;
            MirPlace lhs = bb->stmts[i].assign.lhs;
            if (lhs.deref && type_is_pointer(mir_place_type(body, lhs))) places[n_places++] = lhs;
            for (int p = 0; p < n_places; p++) {
                if (places[p].local >= body->local_count) continue;
                InternedStr symbol = body->locals[places[p].local].global;
                size_t offset = places[p].field ? places[p].field->offset : 0;
                uint32_t k = 0;
                while (k < n && (out[k].symbol != symbol || out[k].offset != offset)) k++;
                if (!symbol || k < n) continue;
                const HirGlobal *g = find_global_in(globals, global_count, symbol);
                if (!g) continue;
                out[n++] = (GlobalPtr){ symbol, offset, g, places[p].field, has_union(g->type), NO_GLOBAL };
            }
        }
    }
    *count = n;
    return out;
}

// ----------------------------------------------------------------------------
// Null narrowing: a `switchInt` on a null test makes the pointer non-null on one edge
// ----------------------------------------------------------------------------

#define MAX_NULL_TESTS 8

typedef struct {
    uint32_t slot;
    bool nonnull_if_true;   // Non-null on the `then` edge (otherwise on the `else` edge)
    // 1 + the slot whose memory `slot = realloc(p, n)` took in the same block, which is
    // still `p`'s where the result is null; else 0
    uint32_t realloc_from;
} NullTest;

static bool stmt_is_noreturn(const MirStmt *st) {
    return st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_CALL &&
           st->assign.rhs.call.is_noreturn;
}

// Does any statement in [from, to) of `bb` assign slot `s` directly?
static bool slot_assigned_in(const MirBody *body, const SlotTable *t, const MirBasicBlock *bb, uint32_t s, int from, int to) {
    for (int i = from; i < to; i++) {
        const MirStmt *st = &bb->stmts[i];
        if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref) continue;
        if (slot_of_place(t, st->assign.lhs) == s) return true;
        // A whole-struct store rewrites every field slot of the struct
        uint32_t lo, hi;
        if (!st->assign.lhs.field && s >= t->n_locals &&
            place_field_slots(t, st->assign.lhs, body->locals[st->assign.lhs.local].type, &lo, &hi) && s >= lo && s < hi) {
            return true;
        }
    }
    return false;
}

// Follow `op` back through the statements of `bb` before `pos`: copies, `!x`,
// `x == 0`, `x != 0`, to the pointers whose nullness decides the branch.
static void collect_null_tests(const CheckCtx *cx, const MirBasicBlock *bb,
                               MirOperand op, int pos, bool polarity,
                               NullTest *out, int *n, int depth) {
    const MirBody *body = cx->body;
    const SlotTable *t = cx->t;
    if (depth > 8 || op.kind != MIR_OP_COPY) return;
    if (op.place.deref) {
        uint32_t known = global_ptr_slot(cx, op.place);
        bool lasts = known != NO_SLOT;
        for (int i = pos; lasts && i < bb->stmt_count; i++) {
            if (may_change_global(cx, &bb->stmts[i], &cx->global_ptrs[known - t->n_slots])) lasts = false;
        }
        if (lasts && *n < MAX_NULL_TESTS) out[(*n)++] = (NullTest){ .slot = known, .nonnull_if_true = polarity };

        // `if (!(lp = p = malloc(n)))` tests what was stored in it, too
        InternedStr symbol = op.place.local < t->n_locals ? body->locals[op.place.local].global : NULL;
        if (!symbol) return;
        GlobalPtr here = { .symbol = symbol, .offset = op.place.field ? op.place.field->offset : 0, .id = NO_GLOBAL };
        for (int i = pos - 1; i >= 0; i--) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN) continue;
            MirPlace lhs = st->assign.lhs;
            if (lhs.deref && lhs.local < t->n_locals &&
                body->locals[lhs.local].global == symbol && lhs.field == op.place.field) {
                MirRvalue rv = st->assign.rhs;
                if (rv.kind == MIR_RV_USE) collect_null_tests(cx, bb, rv.use, i, polarity, out, n, depth + 1);
                if (rv.kind == MIR_RV_CAST) collect_null_tests(cx, bb, rv.cast_from, i, polarity, out, n, depth + 1);
                return;
            }
            if (may_change_global(cx, st, &here)) return;
        }
        return;
    }
    uint32_t s = slot_of_place(t, op.place);
    if (s == NO_SLOT) return;
    // The slot must still hold the tested value when the block ends
    if (slot_assigned_in(body, t, bb, s, pos, bb->stmt_count)) return;

    if (slot_is_pointer(body, t, s) && *n < MAX_NULL_TESTS) {
        out[(*n)++] = (NullTest){ .slot = s, .nonnull_if_true = polarity };
    }

    for (int i = pos - 1; i >= 0; i--) {
        const MirStmt *st = &bb->stmts[i];
        if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref ||
            slot_of_place(t, st->assign.lhs) != s) {
            continue;
        }
        MirRvalue rv = st->assign.rhs;
        switch (rv.kind) {
            case MIR_RV_USE:
                collect_null_tests(cx, bb, rv.use, i, polarity, out, n, depth + 1);
                break;
            case MIR_RV_CAST:
                collect_null_tests(cx, bb, rv.cast_from, i, polarity, out, n, depth + 1);
                break;
            case MIR_RV_UNARY:
                if (rv.unary.op == TOKEN_BANG) {
                    collect_null_tests(cx, bb, rv.unary.operand, i, !polarity, out, n, depth + 1);
                }
                break;
            case MIR_RV_CALL: {
                // `q = realloc(p, n)`, with `p` not set again before the test
                if (rv.call.is_indirect || strcmp(rv.call.func_name, "realloc") != 0 || rv.call.arg_count != 2 ||
                    rv.call.args[0].kind != MIR_OP_COPY) break;
                uint32_t from = slot_of_place(t, rv.call.args[0].place);
                if (from == NO_SLOT || from == s || slot_assigned_in(body, t, bb, from, i + 1, bb->stmt_count)) break;
                for (int k = *n - 1; k >= 0; k--) {
                    if (out[k].slot == s) {
                        out[k].realloc_from = from + 1;
                        break;
                    }
                }
                break;
            }
            case MIR_RV_BINARY: {
                bool ne = rv.binary.op == TOKEN_BANG_EQUAL;
                if (!ne && rv.binary.op != TOKEN_EQUAL_EQUAL) break;
                bool pol = ne ? polarity : !polarity;
                if (is_null_const(rv.binary.rhs)) {
                    collect_null_tests(cx, bb, rv.binary.lhs, i, pol, out, n, depth + 1);
                } else if (is_null_const(rv.binary.lhs)) {
                    collect_null_tests(cx, bb, rv.binary.rhs, i, pol, out, n, depth + 1);
                }
                break;
            }
            default:
                break;
        }
        return;  // Only the last definition before `pos` matters
    }
}

static int block_null_tests(const CheckCtx *cx, const MirBasicBlock *bb, NullTest *out) {
    int n = 0;
    if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
        collect_null_tests(cx, bb, bb->terminator.switch_int.cond, bb->stmt_count, true, out, &n, 0);
    }
    return n;
}

// State on one edge of a null test: the pointer is non-null on one side, null on the other.
// Returns false if the edge is never taken.
static bool apply_null_tests(const CheckCtx *cx, SlotInfo *slots, const NullTest *tests, int n, bool then_edge,
                             Span span) {
    bool is_taken = true;
    for (int k = 0; k < n; k++) {
        SlotInfo *si = &slots[tests[k].slot];
        if (si->state == STATE_BOTTOM) continue;
        if (tests[k].slot >= cx->t->n_slots) {   // A global pointer
            si->null = tests[k].nonnull_if_true == then_edge ? NULL_NONNULL : NULL_MAYBE;
            continue;
        }
        if (tests[k].nonnull_if_true == then_edge) {
            if (si->null == NULL_IS) {   // Never taken, as far as is known: `p = 0; if (p)`
                is_taken = is_taken && cx->is_exposed[tests[k].slot];
                *si = (SlotInfo){ .state = STATE_BOTTOM };
                continue;
            }
            si->null = NULL_NONNULL;
            si->is_checked = !cx->is_exposed[tests[k].slot];
            si->null_span = 0;
            si->null_fn = NULL;
            si->null_ptr = 0;
            si->null_src = 0;
        } else if (si->is_checked) {   // Never taken: `if (!p) return; if (p && p->n)`
            is_taken = false;
            *si = (SlotInfo){ .state = STATE_BOTTOM };
        } else {
            si->null = NULL_IS;
            si->null_span = span_id(cx->spans, span);
            si->null_fn = NULL;
            si->null_ptr = 0;
            si->null_src = tests[k].slot;
            // `realloc` failed: the pointer it was given still owns the memory
            uint32_t from = tests[k].realloc_from;
            if (from && slots[from - 1].state == STATE_MOVED) {
                SlotInfo *old = &slots[from - 1];
                old->state = STATE_INIT;
                old->prov = PROV_HEAP;
                old->move_span = 0;
            }
        }
    }
    return is_taken;
}

// ----------------------------------------------------------------------------
// Addresses of locals left in global variables, or in the caller's memory
// ----------------------------------------------------------------------------
//
// `current = &item; run(); current = 0;` is fine: the global is set again while `item`
// still exists. So a store is followed along every path, and reported if the local can go
// out of scope before the function stores something else in the same place. The same goes
// for memory that a parameter points to, as in Lua's
// `lj.previous = L->errorJmp; L->errorJmp = &lj; ...; L->errorJmp = lj.previous;`, and for
// memory that a named local points to, set once to a pointer from elsewhere, as in SQLite's
// `db = pVdbe->db; db->pnBytesFreed = &v; ...; db->pnBytesFreed = 0;`.

typedef struct {
    InternedStr symbol;    // A global variable; else NULL
    MirLocalId param;      // Else, with `is_param`: the parameter, or named local, that points to it
    bool is_param;
    bool is_local;         // `param` is a named local, not a parameter
    bool is_exact;         // `lo` and `hi` are known: not `table[i]`
    size_t lo, hi;
    const HirType *type;
} GlobalPlace;

static bool is_stored_place(GlobalPlace p) {
    return p.symbol || p.is_param;
}

static bool same_stored_base(GlobalPlace a, GlobalPlace b) {
    return a.symbol == b.symbol && a.is_param == b.is_param && (!a.is_param || a.param == b.param);
}

// The part of a global variable that statement `at` of `bb` writes
static GlobalPlace stored_global(const MirBody *body, const MirBasicBlock *bb, int at) {
    const MirStmt *st = &bb->stmts[at];
    GlobalPlace out = { .is_exact = true };
    if (st->kind != MIR_STMT_ASSIGN || !st->assign.lhs.deref) return out;
    MirPlace place = st->assign.lhs;
    out.type = mir_place_type(body, place);
    size_t size = out.type ? out.type->size : 0;
    // `g[i]` and `g.a[i].b` are computed in steps from the address of `g`, in temps
    for (int i = at;; ) {
        if (place.field) out.lo += place.field->offset;
        const MirLocalDecl *base = &body->locals[place.local];
        // A named local that is not a pointer is memory of this function: `a.items[0] = &x`
        if (!base->global && !base->is_param && !base->is_temp && !type_is_pointer(base->type)) return out;
        if (base->global || !base->is_temp) {
            out.symbol = base->global;
            out.is_param = !base->global;
            out.is_local = !base->global && !base->is_param;
            out.param = place.local;
            out.hi = out.lo + size;
            return out;
        }
        do i--;
        while (i >= 0 && !(bb->stmts[i].kind == MIR_STMT_ASSIGN && !bb->stmts[i].assign.lhs.deref &&
                           bb->stmts[i].assign.lhs.local == place.local));
        if (i < 0) return out;
        const MirRvalue *rhs = &bb->stmts[i].assign.rhs;
        if (rhs->kind == MIR_RV_REF && rhs->ref_place.deref) {
            place = rhs->ref_place;
            continue;
        }
        if (rhs->kind != MIR_RV_BINARY || rhs->binary.lhs.kind != MIR_OP_COPY) return out;
        MirOperand from = rhs->binary.lhs;
        bool is_array = from.type->kind == HIR_TY_ARRAY;
        if (is_array ? !from.place.deref : from.place.deref || !type_is_pointer(from.type)) return out;
        const HirType *elem = is_array ? from.type->array.elem : from.type->pointee;
        if (rhs->binary.rhs.kind == MIR_OP_CONST_INT && rhs->binary.op != TOKEN_MINUS) {
            out.lo += (size_t)rhs->binary.rhs.int_val * elem->size;
        } else {
            out.is_exact = false;
        }
        place = from.place;
    }
}

// Only the end of the function follows statement `at`: every other local dies as well
static bool only_return_follows(const MirBasicBlock *bb, int at) {
    if (bb->terminator.kind != MIR_TERM_RETURN) return false;
    for (int i = at; i < bb->stmt_count; i++) {
        if (bb->stmts[i].kind != MIR_STMT_STORAGE_DEAD) return false;
    }
    return true;
}

// Whether `target` can go out of scope while `stored`, set by statement `at` of block
// `from`, still holds its address
static bool outlives_local(const MirBody *body, MirBlockId from, int at, GlobalPlace stored, MirLocalId target) {
    bool is_main = strcmp(body->name, "main") == 0;   // The program ends with it
    bool *seen = xcalloc(body->block_count, sizeof(bool));
    MirBlockId *work = xmalloc((body->block_count + 1) * sizeof(MirBlockId));
    uint32_t n = 0;
    bool found = false;
    work[n++] = from;
    for (int start = at + 1; n > 0 && !found; start = 0) {
        const MirBasicBlock *bb = &body->blocks[work[--n]];
        bool ends = false;
        for (int i = start; i < bb->stmt_count && !ends; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind == MIR_STMT_STORAGE_DEAD) {
                if (st->dead_local != target) continue;
                ends = true;
                found = !(is_main && only_return_follows(bb, i));
            } else if (stmt_is_noreturn(st)) {
                ends = true;
            } else {
                GlobalPlace g = stored_global(body, bb, i);
                ends = is_stored_place(g) && same_stored_base(g, stored) && g.is_exact && stored.is_exact &&
                       g.lo <= stored.lo && g.hi >= stored.hi;
            }
        }
        if (ends) continue;
        // Parameters live until the function returns
        if (bb->terminator.kind == MIR_TERM_RETURN) found = !is_main;
        MirBlockId succs[2];
        int count = block_succs(bb, succs);
        for (int k = 0; k < count; k++) {
            if (seen[succs[k]]) continue;
            seen[succs[k]] = true;
            work[n++] = succs[k];
        }
    }
    free(seen);
    free(work);
    return found;
}

// Reports the address of local `target`, stored by statement `at` of block `b` through a local
// that does not always point to the same memory, so that nothing can store something else there
static void report_moving_store(const CheckCtx *cx, MirBlockId b, int at, GlobalPlace stored, MirLocalId target) {
    char msg[320];
    snprintf(msg, sizeof(msg), "dangling pointer: cannot store address of stack variable `%s` into outliving pointer `%s`",
             cx->body->locals[target].name, cx->body->locals[stored.param].name);
    diag_emit(cx->diag, DIAG_ERROR, cx->body->blocks[b].stmts[at].span, msg,
              "it is set more than once, so nothing can put something else there for certain");
}

static void report_kept_address(const CheckCtx *cx, MirBlockId b, int at, GlobalPlace stored, MirLocalId target) {
    if (!outlives_local(cx->body, b, at, stored, target)) return;
    const char *local = cx->body->locals[target].name;
    char path[96] = "", msg[320];
    if (stored.is_param) {
        snprintf(msg, sizeof(msg), "dangling pointer: cannot store address of stack variable `%s` into outliving pointer `%s`",
                 local, cx->body->locals[stored.param].name);
        diag_emit(cx->diag, DIAG_ERROR, cx->body->blocks[b].stmts[at].span, msg,
                  "store something else there before the local is gone");
        return;
    }
    const HirGlobal *g = find_global(cx, stored.symbol);
    if (g && g->type->kind == HIR_TY_STRUCT && stored.is_exact) {
        mir_field_path(g->type, stored.lo, stored.type, path, sizeof(path));
    }
    snprintf(msg, sizeof(msg),
             "dangling pointer: %s variable `%s%s` can still hold the address of `%s` when `%s` goes out of scope",
             g && g->link_name != g->name ? "static" : "global", g ? g->name : stored.symbol, path, local, local);
    diag_emit(cx->diag, DIAG_ERROR, cx->body->blocks[b].stmts[at].span, msg,
              "store something else there before the local is gone");
}

// Checks statement `at` of block `b`, if it stores the address of a local in a global
static void check_global_store(const CheckCtx *cx, const SlotInfo *slots, MirBlockId b, int at) {
    const MirBasicBlock *bb = &cx->body->blocks[b];
    const MirStmt *st = &bb->stmts[at];
    if (st->kind != MIR_STMT_ASSIGN || !st->assign.lhs.deref) return;
    const MirRvalue *rhs = &st->assign.rhs;
    HirType *ty = mir_place_type(cx->body, st->assign.lhs);
    MirLocalId target;
    if (type_is_pointer(ty)) {
        if (rvalue_target(cx, slots, rhs, &target) == PROV_UNKNOWN) return;
        GlobalPlace stored = stored_global(cx->body, bb, at);
        if (stored.is_local) {
            // Through a local that points to memory from elsewhere, which outlives the function.
            // Memory of its own, or of a local, is followed by the ownership and borrow checks.
            uint32_t s = slot_of_place(cx->t, (MirPlace){ .local = stored.param });
            if (s == NO_SLOT || slots[s].prov != PROV_UNKNOWN) return;
            if (!is_set_once(cx->body, stored.param)) {
                report_moving_store(cx, b, at, stored, target);
                return;
            }
        }
        if (stored.symbol || (stored.is_param && !is_param_set(cx->body, stored.param)) || stored.is_local) {
            report_kept_address(cx, b, at, stored, target);
        }
        return;
    }
    // A struct: look at each pointer in it
    uint32_t lo, hi;
    if (rhs->kind != MIR_RV_USE || rhs->use.kind != MIR_OP_COPY ||
        !place_field_slots(cx->t, rhs->use.place, rhs->use.type, &lo, &hi)) return;
    size_t start = rhs->use.place.field ? rhs->use.place.field->offset : 0;
    for (uint32_t f = lo; f < hi; f++) {
        if (slots[f].prov != PROV_LOCAL_STACK && slots[f].prov != PROV_LOCAL_LOAN) continue;
        GlobalPlace stored = stored_global(cx->body, bb, at);
        if (!stored.symbol) return;   // Through a parameter: transfer_stmt looks at those
        stored.lo += cx->t->field[f].offset - start;
        stored.hi = stored.lo + 8;
        stored.type = cx->t->field[f].type;
        report_kept_address(cx, b, at, stored, slots[f].target_local);
    }
}

// ----------------------------------------------------------------------------
// Which parameters a function's result may point into
// ----------------------------------------------------------------------------

static bool may_hold_pointer(const HirType *ty) {
    return ty && (ty->kind == HIR_TY_POINTER || ty->kind == HIR_TY_STRUCT);
}

// The parameters that pointer value `op` may point into; `into` has them for each local
static uint64_t operand_flow(const uint64_t *into, MirOperand op) {
    if (op.kind != MIR_OP_COPY || !op.type) return 0;
    if (op.type->kind == HIR_TY_ARRAY) return op.place.deref ? into[op.place.local] : 0;   // `s->text`
    if ((op.type->kind != HIR_TY_POINTER && op.type->kind != HIR_TY_STRUCT) || op.place.deref) return 0;
    return into[op.place.local];   // A struct counts as a whole: `box`, `box.text`
}

static uint64_t rvalue_flow(const ResultFlows *flows, const uint64_t *into, const MirRvalue *rhs) {
    switch (rhs->kind) {
        case MIR_RV_USE:    return operand_flow(into, rhs->use);
        case MIR_RV_CAST:   return operand_flow(into, rhs->cast_from);
        case MIR_RV_BINARY: return operand_flow(into, rhs->binary.lhs);
        case MIR_RV_REF:    return rhs->ref_place.deref ? into[rhs->ref_place.local] : 0;
        case MIR_RV_CALL: {
            uint64_t params = result_flow(flows, rhs), out = 0;
            for (int a = 0; a < rhs->call.arg_count && a < 64; a++) {
                if (params >> a & 1) out |= operand_flow(into, rhs->call.args[a]);
            }
            return out;
        }
        default: return 0;
    }
}

static uint64_t compute_result_flow(const ResultFlows *flows, const MirBody *body) {
    if (!type_is_pointer(body->return_type)) return 0;
    uint32_t n = body->local_count;
    size_t row = n * sizeof(uint64_t);
    uint64_t *in = xcalloc(body->block_count, row);
    uint64_t *cur = xmalloc(row);
    uint64_t result = 0;
    for (uint32_t l = 0, param = 0; l < n && param < 64; l++) {
        if (body->locals[l].is_param) in[l] = (uint64_t)1 << param++;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            memcpy(cur, in + (size_t)b * n, row);
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) continue;
                bool is_pointer = type_is_pointer(body->locals[st->assign.lhs.local].type);
                cur[st->assign.lhs.local] = is_pointer ? rvalue_flow(flows, cur, &st->assign.rhs) : 0;
            }
            if (bb->terminator.kind == MIR_TERM_RETURN && bb->terminator.has_return_val) {
                result |= operand_flow(cur, bb->terminator.return_val);
            }
            MirBlockId succs[2];
            int count = block_succs(bb, succs);
            for (int k = 0; k < count; k++) {
                uint64_t *to = in + (size_t)succs[k] * n;
                for (uint32_t l = 0; l < n; l++) {
                    if (cur[l] & ~to[l]) {
                        to[l] |= cur[l];
                        changed = true;
                    }
                }
            }
        }
    }
    free(in);
    free(cur);
    return result;
}

// What a function does with some of its pointers, each with its own bit
typedef struct {
    uint64_t kept, returned;
    uint64_t numbered;   // See becomes_number
    uint64_t written;    // Something may be stored where it points
    uint64_t freed;      // It may be freed, here or by a function it is passed to
} PointerUse;

// Follows pointers through `body` and what is computed from them: its parameters, or, if
// `calls` is not NULL, the results of up to 64 calls. A pointer is kept if it may be freed,
// or put anywhere but in a plain local: in a field, through a pointer, or in a local whose
// address is taken.
// Whether `st` turns an address into a number that the file may turn back into a pointer,
// and then free. A leak is better than a second free(), so what owns the memory is not freed
// automatically from there on. It can still be used.
static bool becomes_number(const ResultFlows *flows, const MirBody *body, const MirStmt *st) {
    if (!flows->ints_become_pointers || st->assign.rhs.kind != MIR_RV_CAST) return false;
    const HirType *to = mir_place_type(body, st->assign.lhs);
    return type_is_pointer(st->assign.rhs.cast_from.type) && hir_is_integer(to) && to->size == 8;
}

// Whether `call` may store something where argument `a` points
static bool may_write_to_arg(const ResultFlows *flows, const MirRvalue *call, int a) {
    const HirType *ty = call->call.args[a].type;
    if (type_is_ptr_to_const(ty)) return false;
    if (call->call.has_varargs && a >= call->call.fixed_arg_count) {
        static const char *const names[] = { "printf", "fprintf", "dprintf", "sprintf", "snprintf" };
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
            if (strcmp(call->call.func_name, names[i]) == 0) return false;
        }
        return true;
    }
    const ResultFlow *flow = find_flow(flows, call);
    return !flow || a >= 64 || (flow->written >> a & 1);
}

// Whether `call` only reads through argument `a`, and does not hand it on, as if the
// parameter were a pointer to `const`
static bool only_reads_arg(const ResultFlows *flows, const MirRvalue *call, int a) {
    const ResultFlow *flow = find_flow(flows, call);
    if (!flow || a >= 64 || (call->call.has_varargs && a >= call->call.fixed_arg_count)) return false;
    return !((flow->written | flow->kept | flow->returned | flow->numbered) >> a & 1);
}

// Where pointer `op` comes from, through copies and casts of locals that are set once:
// a parameter, or a pointer loaded from memory, as in `free(state->msg)`
typedef struct {
    int param;      // The parameter it is; 64 if none
    bool loaded;    // It was read from memory
} PointerOrigin;

static PointerOrigin pointer_origin(const MirBody *body, MirOperand op) {
    PointerOrigin none = { .param = 64 };
    for (int depth = 0; depth < 8; depth++) {
        if (op.kind != MIR_OP_COPY) return none;
        if (op.place.deref) return (PointerOrigin){ .param = 64, .loaded = true };
        if (op.place.field) return none;
        MirLocalId l = op.place.local;
        if (body->locals[l].is_param) return (PointerOrigin){ .param = param_index(body, l) };
        if (body->locals[l].global || local_set_count(body, l) != 1) return none;
        const MirRvalue *from = NULL;
        for (uint32_t b = 0; b < body->block_count && !from; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            for (int i = 0; i < bb->stmt_count && !from; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind == MIR_STMT_ASSIGN && !st->assign.lhs.deref && !st->assign.lhs.field &&
                    st->assign.lhs.local == l) from = &st->assign.rhs;
            }
        }
        if (!from) return none;
        if (from->kind == MIR_RV_USE) op = from->use;
        else if (from->kind == MIR_RV_CAST) op = from->cast_from;
        else return none;
    }
    return none;
}

// For each local pointer, the parameter whose memory it ends up in, or -1. zlib's
// `s = ZALLOC(strm, ...); strm->state = s; s->strm = strm;` gives `s` the home `strm`: what is
// stored in `*s` stays in memory that `strm` owns, as `node->next = node` does. Every use of the
// value of `s` must be such a store, a comparison, or a call that neither keeps nor returns it.
static void find_self_homes(const ResultFlows *flows, const MirBody *body, const bool *is_exposed, int *home) {
    uint32_t n = body->local_count;
    bool *bad = xcalloc(n, sizeof(bool));
    bool *is_read = xcalloc(n, sizeof(bool));   // `memset(s, 0, n)` returns `s`, unused
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i <= bb->stmt_count; i++) {
            MirUses it = i < bb->stmt_count ? mir_stmt_uses(&bb->stmts[i]) : mir_terminator_uses(&bb->terminator);
            for (MirUse use; mir_next_use(&it, &use);) {
                if (use.kind != MIR_USE_SET) is_read[use.local] = true;
            }
        }
    }
    for (uint32_t l = 0; l < n; l++) {
        home[l] = -1;
        const MirLocalDecl *d = &body->locals[l];
        bad[l] = d->is_param || d->global || is_exposed[l] || !type_is_pointer(d->type);
    }
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN) continue;
            MirPlace lhs = st->assign.lhs;
            const MirRvalue *rhs = &st->assign.rhs;
            const HirType *lhs_ty = mir_place_type(body, lhs);
            switch (rhs->kind) {
                case MIR_RV_USE:
                case MIR_RV_CAST: {
                    MirOperand op = rhs->kind == MIR_RV_USE ? rhs->use : rhs->cast_from;
                    if (op.kind != MIR_OP_COPY || op.place.deref || bad[op.place.local]) break;
                    MirLocalId l = op.place.local;
                    bool into_param = lhs.deref && body->locals[lhs.local].is_param;
                    int p = into_param ? param_index(body, lhs.local) : 64;
                    if (p >= 64 || (home[l] >= 0 && home[l] != p)) bad[l] = true;
                    else home[l] = p;
                    break;
                }
                case MIR_RV_BINARY:
                    if (type_is_pointer(lhs_ty)) {   // `s + 1`; not `s->buf + n`
                        MirOperand ops[2] = { rhs->binary.lhs, rhs->binary.rhs };
                        for (int k = 0; k < 2; k++) {
                            if (ops[k].kind == MIR_OP_COPY && !ops[k].place.deref) bad[ops[k].place.local] = true;
                        }
                    }
                    break;
                case MIR_RV_UNARY:
                    break;
                case MIR_RV_CALL:
                    for (int a = 0; a < rhs->call.arg_count; a++) {
                        MirOperand op = rhs->call.args[a];
                        if (op.kind != MIR_OP_COPY || op.place.deref) continue;
                        ArgUse au = arg_use(flows, rhs, a);
                        bool result_used = lhs.deref || is_read[lhs.local] || !body->locals[lhs.local].is_temp;
                        if (au.kept || au.numbered || (au.returned && may_hold_pointer(lhs_ty) && result_used)) {
                            bad[op.place.local] = true;
                        }
                    }
                    break;
                case MIR_RV_REF:   // `&s->field` lets what is in `*s` out
                    if (rhs->ref_place.deref) bad[rhs->ref_place.local] = true;
                    break;
                default:
                    if (rhs->kind == MIR_RV_VA_START || rhs->kind == MIR_RV_VA_ARG) {
                        if (rhs->va_ap.kind == MIR_OP_COPY && !rhs->va_ap.place.deref) bad[rhs->va_ap.place.local] = true;
                    }
                    break;
            }
        }
        const MirTerminator *term = &bb->terminator;
        if (term->kind == MIR_TERM_RETURN && term->has_return_val && term->return_val.kind == MIR_OP_COPY) {
            bad[term->return_val.place.local] = true;
        }
    }
    for (uint32_t l = 0; l < n; l++) {
        if (bad[l]) home[l] = -1;
    }
    free(bad);
    free(is_read);
}

static PointerUse compute_pointer_use(const ResultFlows *flows, const MirBody *body,
                                      const MirStmt *const *calls, int call_count) {
    uint32_t n = body->local_count;
    size_t row = n * sizeof(uint64_t);
    PointerUse use = {0};
    uint64_t *in = xcalloc(body->block_count, row);
    uint64_t *cur = xmalloc(row);
    bool *is_exposed = xcalloc(n, sizeof(bool));
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_REF) continue;
            if (!st->assign.rhs.ref_place.deref) is_exposed[st->assign.rhs.ref_place.local] = true;
        }
    }
    int *home = NULL;   // See find_self_homes; only for the parameters' own bits
    if (!calls) {
        home = xmalloc(n * sizeof(int));
        find_self_homes(flows, body, is_exposed, home);
    }
    for (uint32_t l = 0, param = 0; !calls && l < n && param < 64; l++) {
        if (!body->locals[l].is_param) continue;
        in[l] = (uint64_t)1 << param++;
        if (is_exposed[l] && may_hold_pointer(body->locals[l].type)) use.kept |= in[l];
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            memcpy(cur, in + (size_t)b * n, row);
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN) continue;
                MirPlace lhs = st->assign.lhs;
                const MirRvalue *rhs = &st->assign.rhs;
                uint64_t value = 0;
                if (rhs->kind == MIR_RV_CALL) {
                    for (int a = 0; a < rhs->call.arg_count; a++) {
                        uint64_t arg = operand_flow(cur, rhs->call.args[a]);
                        if (!arg) continue;
                        ArgUse au = arg_use(flows, rhs, a);
                        // Freeing a copy of a parameter makes it owned. `free(state->msg)` frees
                        // memory that `state` leads to, but does not keep `state`.
                        PointerOrigin from = au.freed && !calls ? pointer_origin(body, rhs->call.args[a])
                                                                : (PointerOrigin){ .param = 64 };
                        bool frees_loaded = from.loaded && !find_flow(flows, rhs);
                        if (au.kept && !frees_loaded) use.kept |= arg;
                        if (from.param < 64) use.freed |= (uint64_t)1 << from.param;
                        if (au.numbered) use.numbered |= arg;
                        if (may_write_to_arg(flows, rhs, a)) use.written |= arg;
                        if (au.returned) value |= arg;
                    }
                    for (int c = 0; c < call_count; c++) {
                        if (calls[c] == st) value |= (uint64_t)1 << c;
                    }
                } else {
                    value = rvalue_flow(flows, cur, rhs);
                }
                bool is_plain = !lhs.deref && !lhs.field;
                if (lhs.deref) use.written |= cur[lhs.local];
                if (rhs->kind == MIR_RV_VA_START || rhs->kind == MIR_RV_VA_ARG) use.written |= operand_flow(cur, rhs->va_ap);
                if (becomes_number(flows, body, st)) use.numbered |= value;
                if (!may_hold_pointer(mir_place_type(body, lhs))) value = 0;
                // `s->strm = strm`, where `s` is new memory that only `strm` will hold
                bool is_self_store = home && lhs.deref && home[lhs.local] >= 0 && cur[lhs.local] == 0 &&
                                     value == (uint64_t)1 << home[lhs.local];
                if ((!is_plain || is_exposed[lhs.local]) && !is_self_store) use.kept |= value;
                if (is_plain) cur[lhs.local] = value;
            }
            if (bb->terminator.kind == MIR_TERM_RETURN && bb->terminator.has_return_val) {
                use.returned |= operand_flow(cur, bb->terminator.return_val);
            }
            MirBlockId succs[2];
            int count = block_succs(bb, succs);
            for (int k = 0; k < count; k++) {
                uint64_t *to = in + (size_t)succs[k] * n;
                for (uint32_t l = 0; l < n; l++) {
                    if (cur[l] & ~to[l]) {
                        to[l] |= cur[l];
                        changed = true;
                    }
                }
            }
        }
    }
    free(in);
    free(cur);
    free(is_exposed);
    free(home);
    return use;
}

// What `op` leads to: like operand_flow, but a pointer read out of `*p` or `p->f` leads to
// what `p` does, and to what was stored in memory
static uint64_t operand_reach(const uint64_t *of, uint64_t stored, MirOperand op, bool *is_loaded) {
    if (op.kind != MIR_OP_COPY || !(may_hold_pointer(op.type) || op.type->kind == HIR_TY_ARRAY)) return 0;
    if (!op.place.deref) return of[op.place.local];
    if (op.type->kind != HIR_TY_ARRAY) *is_loaded = true;
    return of[op.place.local] | stored;
}

// Finds `reached` and `is_loaded` of `flow`. Returns whether they have changed.
static bool compute_reach(const ResultFlows *flows, ResultFlow *flow) {
    const MirBody *body = flow->body;
    if (!may_hold_pointer(body->return_type)) return false;
    uint32_t n = body->local_count;
    uint64_t *of = xcalloc(n, sizeof(uint64_t));   // What each local may lead to, anywhere in the function
    bool *was_loaded = xcalloc(n, sizeof(bool));
    uint64_t stored = 0, reached = 0;
    bool result_loaded = false;
    for (uint32_t l = 0, param = 0; l < n; l++) {
        if (body->locals[l].is_param) of[l] = param < 64 ? (uint64_t)1 << param++ : ~(uint64_t)0;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN) continue;
                const MirRvalue *rhs = &st->assign.rhs;
                MirPlace lhs = st->assign.lhs;
                uint64_t value = 0, put = 0;
                bool loaded = false;
                MirOperand from[2] = { { .kind = MIR_OP_CONST_INT }, { .kind = MIR_OP_CONST_INT } };
                switch (rhs->kind) {
                    case MIR_RV_USE:    from[0] = rhs->use; break;
                    case MIR_RV_CAST:   from[0] = rhs->cast_from; break;
                    case MIR_RV_BINARY: from[0] = rhs->binary.lhs; from[1] = rhs->binary.rhs; break;
                    case MIR_RV_VA_ARG: from[0] = rhs->va_ap; loaded = true; break;
                    case MIR_RV_REF:
                        value = of[rhs->ref_place.local];
                        if (!rhs->ref_place.deref) put = value;   // Now it can be changed and read as memory
                        loaded = was_loaded[rhs->ref_place.local];
                        break;
                    case MIR_RV_CALL: {
                        const ResultFlow *callee = find_flow(flows, rhs);
                        loaded = callee ? callee->is_loaded : find_borrowing_libc(rhs) < 0;
                        for (int a = 0; a < rhs->call.arg_count; a++) {
                            bool arg_loaded = false;
                            ArgUse use = arg_use(flows, rhs, a);
                            uint64_t arg = operand_reach(of, stored, rhs->call.args[a], &arg_loaded);
                            if (use.kept) put |= arg;
                            if (callee && a < 64 ? callee->reached >> a & 1 : use.returned) {
                                value |= arg;
                                loaded = loaded || arg_loaded;
                            }
                        }
                        if (loaded) value |= stored;
                        break;
                    }
                    default: break;
                }
                for (int k = 0; k < 2; k++) {
                    value |= operand_reach(of, stored, from[k], &loaded);
                    if (from[k].kind == MIR_OP_COPY && !from[k].place.deref) loaded |= was_loaded[from[k].place.local];
                }
                if (!may_hold_pointer(mir_place_type(body, lhs))) value = 0;
                if (lhs.deref) put |= value;
                else if ((value & ~of[lhs.local]) || (loaded && !was_loaded[lhs.local])) {
                    of[lhs.local] |= value;
                    was_loaded[lhs.local] |= loaded;
                    changed = true;
                }
                if (put & ~stored) {
                    stored |= put;
                    changed = true;
                }
            }
            if (bb->terminator.kind == MIR_TERM_RETURN && bb->terminator.has_return_val) {
                MirOperand result = bb->terminator.return_val;
                reached |= operand_reach(of, stored, result, &result_loaded);
                if (result.kind == MIR_OP_COPY && !result.place.deref) result_loaded |= was_loaded[result.place.local];
            }
        }
    }
    free(of);
    free(was_loaded);
    if (reached == flow->reached && result_loaded == flow->is_loaded) return false;
    flow->reached = reached;
    flow->is_loaded = result_loaded;
    return true;
}

// Marks the arguments that calls in `body` only borrow: the callee does not keep them, and
// if they may be in the result, this function does not keep or return that either. After
// `return strcpy(p, s);`, the caller owns `p`.
static void mark_borrowed_args(const ResultFlows *flows, MirBody *body) {
    const MirStmt *with_result[64];
    MirStmt *pending[64];
    int count = 0;
    for (uint32_t b = 0; b < body->block_count; b++) {
        MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i <= bb->stmt_count; i++) {
            bool is_end = i == bb->stmt_count;
            if (count == 64 || (is_end && b + 1 == body->block_count && count > 0)) {
                PointerUse use = compute_pointer_use(flows, body, with_result, count);
                for (int c = 0; c < count; c++) {
                    if ((use.kept | use.returned) >> c & 1) continue;
                    MirRvalue *rhs = &pending[c]->assign.rhs;
                    for (int a = 0; a < rhs->call.arg_count && a < 64; a++) {
                        if (!arg_use(flows, rhs, a).kept) rhs->call.borrowed |= (uint64_t)1 << a;
                    }
                }
                count = 0;
            }
            if (is_end) break;
            MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_CALL) continue;
            MirRvalue *rhs = &st->assign.rhs;
            bool has_result = false;
            for (int a = 0; a < rhs->call.arg_count && a < 64; a++) {
                if (!type_is_pointer(rhs->call.args[a].type)) continue;
                ArgUse use = arg_use(flows, rhs, a);
                if (use.kept) continue;
                if (use.returned && type_is_pointer(mir_place_type(body, st->assign.lhs))) has_result = true;
                else rhs->call.borrowed |= (uint64_t)1 << a;
            }
            if (!has_result) continue;
            pending[count] = st;
            with_result[count++] = st;
        }
    }
}

// ----------------------------------------------------------------------------
// Owners that lose their memory to a stored pointer
// ----------------------------------------------------------------------------
//
// After `g = p + 1;`, `p` must not be freed at the end of its scope: `g` still points into
// its memory. So storing a pointer computed from `p`, in memory or by passing it to a
// function that does, moves `p`, just as storing `p` itself does.

typedef struct {
    uint32_t slot;
    bool is_derived;   // The value is computed from the pointer in `slot`, not a copy that owns it
} PointerSource;

// The pointer fields of struct argument `op`
static int struct_sources(const SlotTable *t, MirOperand op, PointerSource *out) {
    uint32_t lo, hi;
    int n = 0;
    if (op.kind != MIR_OP_COPY || !place_field_slots(t, op.place, op.type, &lo, &hi)) return 0;
    for (uint32_t f = lo; f < hi; f++) out[n++] = (PointerSource){ f, false };
    return n;
}

static int operand_source(const SlotTable *t, MirOperand op, bool is_derived, PointerSource *out) {
    if (op.kind != MIR_OP_COPY || !op.type) return 0;
    if (op.type->kind == HIR_TY_ARRAY && op.place.deref) {   // `p->text`
        *out = (PointerSource){ op.place.local, true };
        return 1;
    }
    uint32_t s = op.place.deref || !type_is_pointer(op.type) ? NO_SLOT : slot_of_place(t, op.place);
    if (s == NO_SLOT) return 0;
    *out = (PointerSource){ s, is_derived };
    return 1;
}

// The slots that the pointer assigned by `st` comes from. `out` has room for every argument.
static int pointer_sources(const ResultFlows *flows, const MirBody *body, const SlotTable *t,
                           const MirStmt *st, PointerSource *out) {
    const MirRvalue *rhs = &st->assign.rhs;
    MirPlace lhs = st->assign.lhs;
    int n = 0;
    if (!type_is_pointer(mir_place_type(body, lhs))) return 0;
    switch (rhs->kind) {
        case MIR_RV_USE: {
            bool is_borrow = !lhs.deref && !lhs.field && body->locals[lhs.local].is_borrow;
            return operand_source(t, rhs->use, is_borrow, out);
        }
        case MIR_RV_CAST:   return operand_source(t, rhs->cast_from, true, out);
        case MIR_RV_BINARY: return operand_source(t, rhs->binary.lhs, true, out);
        case MIR_RV_REF:
            if (!rhs->ref_place.deref) return 0;
            out[0] = (PointerSource){ rhs->ref_place.local, true };
            return 1;
        case MIR_RV_CALL:
            for (int a = 0; a < rhs->call.arg_count; a++) {
                if (!arg_use(flows, rhs, a).returned) continue;
                n += operand_source(t, rhs->call.args[a], true, out + n);
                n += struct_sources(t, rhs->call.args[a], out + n);
            }
            return n;
        default: return 0;
    }
}

// The arguments that a function defined in this file may store. Others are trusted.
// A struct result is not followed, so what may be in it counts as stored.
static int stored_args(const ResultFlows *flows, const MirBody *body, const SlotTable *t, const MirStmt *st,
                       PointerSource *out) {
    const MirRvalue *call = &st->assign.rhs;
    const HirType *result = mir_place_type(body, st->assign.lhs);
    int n = 0;
    if (call->kind != MIR_RV_CALL || !find_flow(flows, call)) return 0;
    for (int a = 0; a < call->call.arg_count; a++) {
        ArgUse use = arg_use(flows, call, a);
        if (!use.kept && !(use.returned && result && result->kind == HIR_TY_STRUCT)) continue;
        n += operand_source(t, call->call.args[a], false, out + n);
        n += struct_sources(t, call->call.args[a], out + n);
    }
    return n;
}

// The slots with an address that `st` turns into a number, itself or in the function it calls
static int numbered_sources(const ResultFlows *flows, const MirBody *body, const SlotTable *t, const MirStmt *st,
                            PointerSource *out) {
    const MirRvalue *rhs = &st->assign.rhs;
    if (becomes_number(flows, body, st)) return operand_source(t, rhs->cast_from, true, out);
    int n = 0;
    for (int a = 0; rhs->kind == MIR_RV_CALL && flows->ints_become_pointers && a < rhs->call.arg_count; a++) {
        if (!arg_use(flows, rhs, a).numbered) continue;
        n += operand_source(t, rhs->call.args[a], true, out + n);
        n += struct_sources(t, rhs->call.args[a], out + n);
    }
    for (int i = 0; i < n; i++) out[i].is_derived = true;
    return n;
}

// The pointer fields of the struct that `st` copies: `count` slots from `from`, to those
// from `to`, or to memory if that is NO_SLOT
static uint32_t copied_fields(const MirBody *body, const SlotTable *t, const MirStmt *st, uint32_t *from, uint32_t *to) {
    const MirRvalue *rhs = &st->assign.rhs;
    uint32_t end, to_end;
    if (rhs->kind != MIR_RV_USE || rhs->use.kind != MIR_OP_COPY ||
        !place_field_slots(t, rhs->use.place, rhs->use.type, from, &end)) return 0;
    if (!place_field_slots(t, st->assign.lhs, mir_place_type(body, st->assign.lhs), to, &to_end)) *to = NO_SLOT;
    return end - *from;
}

typedef struct {
    const ResultFlows *flows;
    const MirBody *body;
    const SlotTable *t;
    PointerSource *sources;    // Room for the sources of any statement
    bool *is_stored;           // Per slot: its value may reach memory
    int32_t *owner_index;      // Per slot: its number among the owners to follow, or -1
    int owner_count;
} StoreCtx;

// The bit of slot `s` when the owners from number `first` on are followed
static uint64_t owner_bit(const StoreCtx *sc, uint32_t s, int first) {
    int k = sc->owner_index[s] - first;
    return sc->owner_index[s] >= 0 && k >= 0 && k < 64 ? (uint64_t)1 << k : 0;
}

// Slot `to` now has the pointer, and maybe the memory, of slot `from`
static void copy_derived(const StoreCtx *sc, uint64_t *of, uint32_t to, uint32_t from, uint64_t value, int first) {
    uint64_t to_bit = owner_bit(sc, to, first), from_bit = from == NO_SLOT ? 0 : owner_bit(sc, from, first);
    if (from == to) return;
    if (to_bit) {
        for (uint32_t s = 0; s < sc->t->n_slots; s++) {
            of[s] &= ~to_bit;
            if (of[s] & from_bit) of[s] |= to_bit;
        }
        value &= ~to_bit;
    }
    of[to] = value;
}

// `of` has, for each slot, the owners that its pointer is computed from. Returns those
// that `st` takes the memory from, and in `numbered` those that becomes_number is about.
static uint64_t derived_transfer(const StoreCtx *sc, uint64_t *of, const MirStmt *st, int first, uint64_t *numbered) {
    *numbered = 0;
    if (st->kind != MIR_STMT_ASSIGN) return 0;
    uint64_t taken = 0, value = 0;
    int numbers = numbered_sources(sc->flows, sc->body, sc->t, st, sc->sources);
    for (int i = 0; i < numbers; i++) {
        *numbered |= of[sc->sources[i].slot] | owner_bit(sc, sc->sources[i].slot, first);
    }
    int n = stored_args(sc->flows, sc->body, sc->t, st, sc->sources);
    for (int i = 0; i < n; i++) taken |= of[sc->sources[i].slot];

    uint32_t from, to;
    uint32_t fields = copied_fields(sc->body, sc->t, st, &from, &to);
    for (uint32_t i = 0; i < fields; i++) {
        if (to == NO_SLOT) taken |= of[from + i];
        else copy_derived(sc, of, to + i, from + i, of[from + i], first);
    }

    n = pointer_sources(sc->flows, sc->body, sc->t, st, sc->sources);
    for (int i = 0; i < n; i++) {
        value |= of[sc->sources[i].slot];
        if (sc->sources[i].is_derived) value |= owner_bit(sc, sc->sources[i].slot, first);
    }
    uint32_t dst = slot_of_place(sc->t, st->assign.lhs);
    if (!type_is_pointer(mir_place_type(sc->body, st->assign.lhs))) return taken;
    if (dst == NO_SLOT && st->assign.lhs.deref) {
        // Into the memory it points into, as in `ret->weight = (double *)(ret + 1)`: that memory
        // does not outlive itself, so its owner keeps it
        uint32_t base = slot_of_place(sc->t, (MirPlace){ .local = st->assign.lhs.local });
        if (base != NO_SLOT) value &= ~(of[base] | owner_bit(sc, base, first));
    }
    if (dst == NO_SLOT) return taken | value;
    copy_derived(sc, of, dst, n == 1 && !sc->sources[0].is_derived ? sc->sources[0].slot : NO_SLOT, value, first);
    return taken;
}

static bool mark_slot(bool *set, uint32_t s) {
    bool is_new = !set[s];
    set[s] = true;
    return is_new;
}

// Finds the slots worth following: those with a pointer computed from them that may be stored
static void find_store_owners(StoreCtx *sc) {
    const MirBody *body = sc->body;
    uint32_t n_slots = sc->t->n_slots;
    bool *is_owner = xcalloc(n_slots, sizeof(bool));
    for (int pass = 0; pass < 2; pass++) {       // First `is_stored`, then the owners
        for (bool changed = true; changed;) {
            changed = false;
            for (uint32_t k = 0; k < body->block_count; k++) {
                // Stored values are followed backwards, owners forwards
                const MirBasicBlock *bb = &body->blocks[pass == 0 ? body->block_count - 1 - k : k];
                for (int i = 0; i < bb->stmt_count; i++) {
                    const MirStmt *st = &bb->stmts[pass == 0 ? bb->stmt_count - 1 - i : i];
                    if (st->kind != MIR_STMT_ASSIGN) continue;
                    uint32_t from, to, dst = slot_of_place(sc->t, st->assign.lhs);
                    uint32_t fields = copied_fields(body, sc->t, st, &from, &to);
                    for (uint32_t f = 0; f < fields; f++) {
                        if (pass == 0 && (to == NO_SLOT || sc->is_stored[to + f])) {
                            changed |= mark_slot(sc->is_stored, from + f);
                        } else if (pass == 1 && to != NO_SLOT && is_owner[from + f]) {
                            changed |= mark_slot(is_owner, to + f);
                        }
                    }
                    if (pass == 0) {
                        int n = stored_args(sc->flows, sc->body, sc->t, st, sc->sources);
                        for (int a = 0; a < n; a++) changed |= mark_slot(sc->is_stored, sc->sources[a].slot);
                    }
                    int numbers = numbered_sources(sc->flows, body, sc->t, st, sc->sources);
                    for (int a = 0; a < numbers; a++) {
                        if (pass == 0) changed |= mark_slot(sc->is_stored, sc->sources[a].slot);
                        else changed |= mark_slot(is_owner, sc->sources[a].slot);
                    }
                    int n = pointer_sources(sc->flows, body, sc->t, st, sc->sources);
                    bool reaches_memory = dst == NO_SLOT || sc->is_stored[dst];
                    for (int a = 0; a < n; a++) {
                        PointerSource src = sc->sources[a];
                        if (pass == 0) {
                            if (reaches_memory) changed |= mark_slot(sc->is_stored, src.slot);
                        } else if (src.is_derived) {
                            if (reaches_memory) changed |= mark_slot(is_owner, src.slot);
                        } else if (dst != NO_SLOT && is_owner[src.slot]) {
                            changed |= mark_slot(is_owner, dst);     // `q = p`: `q` owns it now
                        }
                    }
                }
            }
        }
    }
    for (uint32_t s = 0; s < n_slots; s++) sc->owner_index[s] = is_owner[s] ? sc->owner_count++ : -1;
    free(is_owner);
}

// Adds the owners in `taken` to the `count` slots in `list`
static void record_owners(const StoreCtx *sc, const uint32_t **list, int *count, uint64_t taken, int first, Arena *arena) {
    int extra = 0;
    for (uint64_t rest = taken; rest; rest &= rest - 1) extra++;
    if (extra == 0) return;
    uint32_t *slots = ARENA_ARRAY(arena, uint32_t, (size_t)(*count + extra));
    int n = 0;
    for (; n < *count; n++) slots[n] = (*list)[n];
    for (uint32_t s = 0; s < sc->t->n_slots; s++) {
        if (taken & owner_bit(sc, s, first)) slots[n++] = s;
    }
    *list = slots;
    *count = n;
}

static void find_given_up(const ResultFlows *flows, MirBody *body, Arena *arena) {
    bool allocates = false;
    int max_args = 1;
    for (uint32_t b = 0; b < body->block_count; b++) {
        for (int i = 0; i < body->blocks[b].stmt_count; i++) {
            const MirStmt *st = &body->blocks[b].stmts[i];
            if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_CALL) continue;
            allocates |= is_malloc_call(st->assign.rhs);
            if (st->assign.rhs.call.arg_count > max_args) max_args = st->assign.rhs.call.arg_count;
        }
    }
    for (int k = 0; k < flows->count && !allocates; k++) {
        allocates = flows->items[k].body == body && flows->items[k].freed;   // Parameters it may free
    }
    if (!allocates) return;   // It owns nothing

    SlotTable table = slot_table_build(body);
    uint32_t n = table.n_slots, max_fields = 0;
    for (uint32_t l = 0; l < table.n_locals; l++) {
        if (table.count[l] > max_fields) max_fields = table.count[l];
    }
    StoreCtx sc = {
        .flows = flows, .body = body, .t = &table,
        .sources = xmalloc((size_t)max_args * (1 + max_fields) * sizeof(PointerSource)),
        .is_stored = xcalloc(n, sizeof(bool)),
        .owner_index = xmalloc(n * sizeof(int32_t)),
    };
    find_store_owners(&sc);
    if (sc.owner_count == 0) {   // No slot has a pointer computed from it that may be stored
        free(sc.sources);
        free(sc.is_stored);
        free(sc.owner_index);
        slot_table_free(&table);
        return;
    }
    size_t row = n * sizeof(uint64_t);
    uint64_t *in = xmalloc(body->block_count * row);
    uint64_t *cur = xmalloc(row), numbered;
    for (int first = 0; first < sc.owner_count; first += 64) {
        memset(in, 0, body->block_count * row);
        for (bool changed = true; changed;) {
            changed = false;
            for (uint32_t b = 0; b < body->block_count; b++) {
                const MirBasicBlock *bb = &body->blocks[b];
                memcpy(cur, in + (size_t)b * n, row);
                for (int i = 0; i < bb->stmt_count; i++) derived_transfer(&sc, cur, &bb->stmts[i], first, &numbered);
                MirBlockId succs[2];
                int count = block_succs(bb, succs);
                for (int k = 0; k < count; k++) {
                    uint64_t *to = in + (size_t)succs[k] * n;
                    for (uint32_t s = 0; s < n; s++) {
                        if (!(cur[s] & ~to[s])) continue;
                        to[s] |= cur[s];
                        changed = true;
                    }
                }
            }
        }
        for (uint32_t b = 0; b < body->block_count; b++) {
            MirBasicBlock *bb = &body->blocks[b];
            memcpy(cur, in + (size_t)b * n, row);
            for (int i = 0; i < bb->stmt_count; i++) {
                MirStmt *st = &bb->stmts[i];
                uint64_t taken = derived_transfer(&sc, cur, st, first, &numbered);
                record_owners(&sc, &st->given_up, &st->given_up_count, taken, first, arena);
                record_owners(&sc, &st->numbered, &st->numbered_count, numbered, first, arena);
            }
        }
    }
    free(in);
    free(cur);
    free(sc.sources);
    free(sc.is_stored);
    free(sc.owner_index);
    slot_table_free(&table);
}

static bool casts_int_to_pointer(const MirBody *body) {
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_CAST &&
                hir_is_integer(st->assign.rhs.cast_from.type) &&
                type_is_pointer(mir_place_type(body, st->assign.lhs))) return true;
        }
    }
    return false;
}

// Whether the end of `body`, or a `return`, can be reached
static bool can_return(const MirBody *body) {
    bool *seen = xcalloc(body->block_count, sizeof(bool));
    MirBlockId *work = xmalloc(body->block_count * sizeof(MirBlockId));
    uint32_t n = 0;
    bool found = false;
    seen[0] = true;
    work[n++] = 0;
    while (n > 0 && !found) {
        const MirBasicBlock *bb = &body->blocks[work[--n]];
        bool ends = false;
        for (int i = 0; i < bb->stmt_count && !ends; i++) ends = stmt_is_noreturn(&bb->stmts[i]);
        if (ends) continue;
        MirBlockId succs[2];
        int count = block_succs(bb, succs), from = 0;
        if (bb->terminator.kind == MIR_TERM_SWITCH_INT &&
            bb->terminator.switch_int.cond.kind == MIR_OP_CONST_INT) {   // `while (1)`
            from = bb->terminator.switch_int.cond.int_val == 0;
            count = from + 1;
        }
        found = bb->terminator.kind == MIR_TERM_RETURN;
        for (int k = from; k < count; k++) {
            if (seen[succs[k]]) continue;
            seen[succs[k]] = true;
            work[n++] = succs[k];
        }
    }
    free(seen);
    free(work);
    return found;
}

// Marks the calls of functions in this file that never return, like `die("...")`
static void find_noreturn_calls(MirModule *mir) {
    bool *is_known = xcalloc((size_t)mir->body_count + 1, sizeof(bool));
    for (bool changed = true; changed;) {
        changed = false;
        for (int f = 0; f < mir->body_count; f++) {
            const MirBody *callee = mir->bodies[f];
            if (is_known[f] || callee->block_count == 0 || callee->blocks[0].terminator.kind == MIR_TERM_NONE ||
                can_return(callee)) continue;
            is_known[f] = changed = true;
            for (int i = 0; i < mir->body_count; i++) {
                for (uint32_t b = 0; b < mir->bodies[i]->block_count; b++) {
                    MirBasicBlock *bb = &mir->bodies[i]->blocks[b];
                    for (int k = 0; k < bb->stmt_count; k++) {
                        MirRvalue *rhs = &bb->stmts[k].assign.rhs;
                        if (bb->stmts[k].kind == MIR_STMT_ASSIGN && rhs->kind == MIR_RV_CALL &&
                            !rhs->call.is_indirect && rhs->call.func_name == callee->name) rhs->call.is_noreturn = true;
                    }
                }
            }
        }
    }
    free(is_known);
}

static bool calls_what_may_free(const ResultFlows *flows, const MirBody *body) {
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_CALL &&
                !frees_nothing(flows, &st->assign.rhs)) return true;
        }
    }
    return false;
}

// ----------------------------------------------------------------------------
// Allocators: functions of the file that return new memory, as `malloc` does
// ----------------------------------------------------------------------------
//
// A function is an allocator if every value it returns is null or new memory, from `malloc`,
// `calloc` or another allocator, and it keeps no other pointer to that memory: `xmalloc`,
// which stops the program when `malloc` fails, or a constructor that allocates a struct and
// fills it in. Its caller then owns the result, as it owns what `malloc` returns: it is freed
// automatically, and checked for use after free and after a move. Whether the result may be
// null is worked out later, by the safety checks of the function itself (find_allocator_nulls).
// `realloc` is not one: its result is not tracked, as the old memory may live on in it.

// Where a local's value may come from, as bits
enum { FROM_NEW = 1, FROM_NULL = 2, FROM_OTHER = 4 };

static bool is_new_memory_call(const ResultFlows *flows, const MirRvalue *rhs) {
    if (rhs->kind != MIR_RV_CALL || rhs->call.is_indirect) return false;
    if (strcmp(rhs->call.func_name, "malloc") == 0 || strcmp(rhs->call.func_name, "calloc") == 0) return true;
    const ResultFlow *flow = find_flow(flows, rhs);
    return flow && flow->allocates;
}

static uint8_t new_memory_source(const uint8_t *cur, const bool *is_exposed, MirOperand op) {
    if (op.kind == MIR_OP_CONST_INT && op.int_val == 0) return FROM_NULL;
    if (op.kind != MIR_OP_COPY || op.place.deref || op.place.field || is_exposed[op.place.local]) return FROM_OTHER;
    return cur[op.place.local];
}

// Whether `body` is an allocator, given what is known of the others in `flows`
static bool returns_new_memory(const ResultFlows *flows, const MirBody *body) {
    uint32_t n = body->local_count, nb = body->block_count;
    bool result = false;
    uint8_t *in = xcalloc((size_t)nb * n + 1, 1), *cur = xmalloc(n + 1);
    bool *reached = xcalloc(nb, sizeof(bool)), *is_exposed = xcalloc(n + 1, sizeof(bool));
    const MirStmt **calls = xmalloc(64 * sizeof(*calls));
    if (!in || !cur || !reached || !is_exposed || !calls) goto done;

    // The calls whose results may be returned, and the locals whose address is taken
    int call_count = 0;
    for (uint32_t b = 0; b < nb; b++) {
        for (int i = 0; i < body->blocks[b].stmt_count; i++) {
            const MirStmt *st = &body->blocks[b].stmts[i];
            if (st->kind != MIR_STMT_ASSIGN) continue;
            if (st->assign.rhs.kind == MIR_RV_REF && !st->assign.rhs.ref_place.deref) {
                is_exposed[st->assign.rhs.ref_place.local] = true;
            }
            if (is_new_memory_call(flows, &st->assign.rhs)) {
                if (call_count == 64) goto done;
                calls[call_count++] = st;
            }
        }
    }
    if (call_count == 0) goto done;

    for (uint32_t l = 0; l < n; l++) {
        if (body->locals[l].is_param || is_exposed[l]) in[l] = FROM_OTHER;
    }
    reached[0] = true;
    bool returns_new = false, returns_other = false;
    for (bool changed = true; changed;) {
        changed = false;
        returns_new = returns_other = false;
        for (uint32_t b = 0; b < nb; b++) {
            if (!reached[b]) continue;
            const MirBasicBlock *bb = &body->blocks[b];
            memcpy(cur, in + (size_t)b * n, n);
            bool ends = false;
            for (int i = 0; i < bb->stmt_count && !ends; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN) continue;
                const MirRvalue *rhs = &st->assign.rhs;
                if (rhs->kind == MIR_RV_CALL && rhs->call.is_noreturn) ends = true;
                MirPlace lhs = st->assign.lhs;
                if (lhs.deref || lhs.field || is_exposed[lhs.local]) continue;
                uint8_t from = FROM_OTHER;
                if (is_new_memory_call(flows, rhs)) from = FROM_NEW;
                else if (rhs->kind == MIR_RV_USE) from = new_memory_source(cur, is_exposed, rhs->use);
                else if (rhs->kind == MIR_RV_CAST) from = new_memory_source(cur, is_exposed, rhs->cast_from);
                cur[lhs.local] = from;
            }
            if (ends) continue;
            if (bb->terminator.kind == MIR_TERM_RETURN) {
                uint8_t from = bb->terminator.has_return_val
                                   ? new_memory_source(cur, is_exposed, bb->terminator.return_val) : FROM_OTHER;
                returns_new |= (from & FROM_NEW) != 0;
                returns_other |= (from & FROM_OTHER) != 0 || from == 0;
            }
            MirBlockId succs[2];
            int sc = 0;
            if (bb->terminator.kind == MIR_TERM_GOTO) {
                succs[sc++] = bb->terminator.goto_target;
            } else if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
                succs[sc++] = bb->terminator.switch_int.then_bb;
                succs[sc++] = bb->terminator.switch_int.else_bb;
            }
            for (int k = 0; k < sc; k++) {
                uint8_t *dst = in + (size_t)succs[k] * n;
                if (!reached[succs[k]]) {
                    reached[succs[k]] = changed = true;
                    memcpy(dst, cur, n);
                    continue;
                }
                for (uint32_t l = 0; l < n; l++) {
                    if ((dst[l] | cur[l]) != dst[l]) {
                        dst[l] |= cur[l];
                        changed = true;
                    }
                }
            }
        }
    }
    if (!returns_new || returns_other) goto done;

    // No other pointer to the memory it returns may be kept, nor may it be freed
    PointerUse use = compute_pointer_use(flows, body, calls, call_count);
    result = ((use.kept | use.numbered) & use.returned) == 0;
done:
    free(in);
    free(cur);
    free(reached);
    free(is_exposed);
    free(calls);
    return result;
}

// ----------------------------------------------------------------------------
// Integers that are never 0
// ----------------------------------------------------------------------------
//
// SQLite sets its error codes with calls: `rc = SQLITE_CORRUPT_BKPT;` is
// `rc = sqlite3CorruptError(__LINE__);`, which returns `sqlite3ReportError(11, ...)`, which
// returns its first parameter. So for each function that returns an integer, this works out
// whether that is never 0, given that some of its parameters are not.

typedef struct NonZero {
    bool holds;        // The value is not 0 if none of `params` is
    uint64_t params;   // Bit i: parameter i, as ResultFlow counts them
} NonZero;

static bool is_plain_copy(MirOperand op) {
    return op.kind == MIR_OP_COPY && !op.place.deref && !op.place.field;
}

// Whether a value of type `from` that is not 0 is not 0 as a `to` either
static bool keeps_nonzero(const HirType *from, const HirType *to) {
    return from && to && hir_is_integer(from) && hir_is_integer(to) &&
           (to->kind == HIR_TY_BOOL || to->size >= from->size);
}

// Of `op`, converted to type `to`, given what is known of the locals
static NonZero nonzero_operand(const NonZero *locals, MirOperand op, const HirType *to) {
    if (!to || !hir_is_integer(to)) return (NonZero){0};
    if (op.kind == MIR_OP_CONST_INT) {
        unsigned long long v = (unsigned long long)op.int_val;
        if (to->kind != HIR_TY_BOOL && to->size < 8) v &= (1ULL << to->size * 8) - 1;
        return (NonZero){ .holds = v != 0 };
    }
    if (!is_plain_copy(op) || !keeps_nonzero(op.type, to)) return (NonZero){0};
    return locals[op.place.local];
}

// Of the value that a local of type `to` is set to
static NonZero nonzero_rvalue(const ResultFlows *flows, const NonZero *locals, const MirRvalue *rhs, const HirType *to) {
    if (rhs->kind == MIR_RV_USE) return nonzero_operand(locals, rhs->use, to);
    if (rhs->kind == MIR_RV_CAST) return nonzero_operand(locals, rhs->cast_from, to);
    if (rhs->kind != MIR_RV_CALL || rhs->call.atomic_op || !keeps_nonzero(rhs->call.result_type, to)) return (NonZero){0};
    const ResultFlow *flow = find_flow(flows, rhs);
    if (!flow || !flow->nonzero || flow->body->is_weak) return (NonZero){0};
    NonZero out = { .holds = true };
    for (int a = 0; a < 64 && flow->nonzero_if >> a; a++) {
        if (!(flow->nonzero_if >> a & 1)) continue;
        if (a >= rhs->call.arg_count) return (NonZero){0};
        NonZero arg = nonzero_operand(locals, rhs->call.args[a], rhs->call.args[a].type);
        if (!arg.holds) return (NonZero){0};
        out.params |= arg.params;
    }
    return out;
}

// Per local that is in `wanted`, or that one of those is set to: whether every value it is ever
// set to is not 0. The caller frees the result.
static NonZero *find_nonzero_locals(const ResultFlows *flows, const MirBody *body, bool *wanted) {
    NonZero *out = xcalloc(body->local_count + 1, sizeof(NonZero));
    bool *is_set = xcalloc(body->local_count + 1, sizeof(bool)), *is_bad = xcalloc(body->local_count + 1, sizeof(bool));
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            for (int i = 0; i < body->blocks[b].stmt_count; i++) {
                const MirStmt *st = &body->blocks[b].stmts[i];
                if (st->kind != MIR_STMT_ASSIGN) continue;
                const MirRvalue *rhs = &st->assign.rhs;
                if (rhs->kind == MIR_RV_REF && !rhs->ref_place.deref) is_bad[rhs->ref_place.local] = true;
                if (st->assign.lhs.deref) continue;
                uint32_t l = st->assign.lhs.local;
                is_set[l] = true;
                if (st->assign.lhs.field) is_bad[l] = true;
                if (!wanted[l]) continue;
                for (int a = 0, n = rhs->kind == MIR_RV_CALL ? rhs->call.arg_count : 1; a < n; a++) {
                    MirOperand from = rhs->kind == MIR_RV_CALL ? rhs->call.args[a] : rhs->kind == MIR_RV_USE ? rhs->use
                                      : rhs->kind == MIR_RV_CAST ? rhs->cast_from : (MirOperand){ .kind = MIR_OP_CONST_INT };
                    if (!is_plain_copy(from) || wanted[from.place.local]) continue;
                    wanted[from.place.local] = changed = true;
                }
            }
        }
    }
    // They hold until something sets the local to a value that may be 0
    for (uint32_t l = 0; l < body->local_count; l++) {
        const HirType *ty = body->locals[l].type;
        bool is_param = body->locals[l].is_param;
        int index = is_param ? param_index(body, l) : 0;
        out[l].holds = wanted[l] && !is_bad[l] && !body->locals[l].global && ty && hir_is_integer(ty) &&
                       (is_param ? index < 64 : is_set[l]);
        if (out[l].holds && is_param) out[l].params = (uint64_t)1 << index;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            for (int i = 0; i < body->blocks[b].stmt_count; i++) {
                const MirStmt *st = &body->blocks[b].stmts[i];
                if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || !out[st->assign.lhs.local].holds) continue;
                uint32_t l = st->assign.lhs.local;
                NonZero v = nonzero_rvalue(flows, out, &st->assign.rhs, body->locals[l].type);
                if (v.holds && !(v.params & ~out[l].params)) continue;
                out[l].holds = v.holds;
                out[l].params |= v.params;
                changed = true;
            }
        }
    }
    free(is_set);
    free(is_bad);
    return out;
}

// Whether the integer that `body` returns is never 0
static NonZero returns_nonzero(const ResultFlows *flows, const MirBody *body) {
    NonZero out = { .holds = true };
    bool *reached = xcalloc(body->block_count + 1, sizeof(bool)), *wanted = xcalloc(body->local_count + 1, sizeof(bool));
    reached[0] = true;
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            bool ends = !reached[b];
            for (int i = 0; i < bb->stmt_count && !ends; i++) ends = stmt_is_noreturn(&bb->stmts[i]);
            if (ends) continue;
            const MirTerminator *term = &bb->terminator;
            if (term->kind == MIR_TERM_RETURN) {
                // Most functions end here: `return 0;`
                if (!term->has_return_val || (term->return_val.kind != MIR_OP_CONST_INT && !is_plain_copy(term->return_val)) ||
                    (term->return_val.kind == MIR_OP_CONST_INT &&
                     !nonzero_operand(NULL, term->return_val, body->return_type).holds)) {
                    out.holds = changed = false;
                    break;
                }
                if (is_plain_copy(term->return_val)) wanted[term->return_val.place.local] = true;
                continue;
            }
            MirBlockId to[2] = { b, b };
            if (term->kind == MIR_TERM_GOTO) to[0] = term->goto_target;
            if (term->kind == MIR_TERM_SWITCH_INT) {
                to[0] = term->switch_int.then_bb;
                to[1] = term->switch_int.else_bb;
            }
            for (int k = 0; k < 2; k++) {
                if (reached[to[k]]) continue;
                reached[to[k]] = changed = true;
            }
        }
    }
    NonZero *locals = out.holds ? find_nonzero_locals(flows, body, wanted) : NULL;
    for (uint32_t b = 0; b < body->block_count && out.holds; b++) {
        const MirTerminator *term = &body->blocks[b].terminator;
        if (!reached[b] || term->kind != MIR_TERM_RETURN || !term->has_return_val) continue;
        NonZero v = nonzero_operand(locals, term->return_val, body->return_type);
        out.holds = v.holds;
        out.params |= v.params;
    }
    free(locals);
    free(reached);
    free(wanted);
    return out;
}

static void find_nonzero_results(MirModule *const *mods, ResultFlows *all) {
    // What is known of callees helps their callers
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < all->count; i++) {
            ResultFlow *flow = &all->items[i];
            if (flow->nonzero || !flow->body->return_type || !hir_is_integer(flow->body->return_type)) continue;
            NonZero result = returns_nonzero(mods[flow->module]->flows, flow->body);
            if (!result.holds) continue;
            flow->nonzero_if = result.params;
            flow->nonzero = changed = true;
        }
    }
}

static void find_allocators(MirModule *const *mods, int mod_count, ResultFlows *all) {
    // An allocator may call another: callees are found first
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < all->count; i++) {
            ResultFlow *flow = &all->items[i];
            const HirType *ret = flow->body->return_type;
            if (flow->allocates || !ret || ret->kind != HIR_TY_POINTER) continue;
            if (returns_new_memory(mods[flow->module]->flows, flow->body)) flow->allocates = changed = true;
        }
    }
    for (int m = 0; m < mod_count; m++) {
        for (int i = 0; i < mods[m]->body_count; i++) {
            MirBody *body = mods[m]->bodies[i];
            for (uint32_t b = 0; b < body->block_count; b++) {
                for (int s = 0; s < body->blocks[b].stmt_count; s++) {
                    MirStmt *st = &body->blocks[b].stmts[s];
                    if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_CALL) continue;
                    MirRvalue *call = &st->assign.rhs;
                    const ResultFlow *flow = find_flow(mods[m]->flows, call);
                    call->call.allocates = flow && flow->allocates;
                }
            }
        }
    }
}

void mir_infer_flows(MirModule *const *mods, int mod_count, Arena *arena) {
    // One list of the functions of all the files, which each file sees through its own header
    ResultFlows all = {0};
    size_t total = 0;
    for (int m = 0; m < mod_count; m++) {
        find_noreturn_calls(mods[m]);
        total += (size_t)mods[m]->body_count;
        for (int i = 0; i < mods[m]->body_count; i++) {
            all.ints_become_pointers = all.ints_become_pointers || casts_int_to_pointer(mods[m]->bodies[i]);
        }
    }
    all.items = ARENA_ARRAY(arena, ResultFlow, total + 1);
    for (int m = 0; m < mod_count; m++) {
        for (int i = 0; i < mods[m]->body_count; i++) {
            const MirBody *body = mods[m]->bodies[i];
            bool is_prototype = body->block_count == 0 || body->blocks[0].terminator.kind == MIR_TERM_NONE;
            if (!is_prototype) all.items[all.count++] = (ResultFlow){ .body = body, .module = m };
        }
    }
    for (int m = 0; m < mod_count; m++) {
        ResultFlows *flows = ARENA_NEW(arena, ResultFlows);
        *flows = all;
        flows->module = m;
        mods[m]->flows = flows;
    }
    // Functions can pass their parameters on to each other, also in circles
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < all.count; i++) {
            ResultFlow *flow = &all.items[i];
            const ResultFlows *flows = mods[flow->module]->flows;
            if (flow->body->param_count == 0) continue;
            uint64_t params = compute_result_flow(flows, flow->body);
            PointerUse use = compute_pointer_use(flows, flow->body, NULL, 0);
            if (params == flow->params && use.kept == flow->kept && use.returned == flow->returned &&
                use.numbered == flow->numbered && use.written == flow->written && use.freed == flow->freed) continue;
            flow->params = params;
            flow->freed = use.freed;
            flow->kept = use.kept;
            flow->returned = use.returned;
            flow->numbered = use.numbered;
            flow->written = use.written;
            changed = true;
        }
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < all.count; i++) changed |= compute_reach(mods[all.items[i].module]->flows, &all.items[i]);
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < all.count; i++) {
            ResultFlow *flow = &all.items[i];
            if (flow->may_free || !calls_what_may_free(mods[flow->module]->flows, flow->body)) continue;
            flow->may_free = changed = true;
        }
    }
    find_allocators(mods, mod_count, &all);
    find_nonzero_results(mods, &all);
    for (int m = 0; m < mod_count; m++) {
        for (int i = 0; i < mods[m]->body_count; i++) {
            if (mods[m]->bodies[i]->block_count == 0) continue;
            mark_borrowed_args(mods[m]->flows, mods[m]->bodies[i]);
            find_given_up(mods[m]->flows, mods[m]->bodies[i], arena);
        }
    }
}

// ----------------------------------------------------------------------------
// Global pointers that are never null
// ----------------------------------------------------------------------------
//
// `static void *(*allocate)(size_t) = malloc;` starts out set, and only this file can change
// it. If nothing here takes its address or stores a value in it that may be null, it needs
// no check before it is used.

// Whether temp `op` is the address of a global itself, rather than what is stored there
static void forget_global(const CheckCtx *cx, const HirGlobal *g) {
    if (!g) return;
    int i = (int)(g - cx->globals);
    if (cx->escaped_globals) {
        cx->escaped_globals[i] = true;
        return;
    }
    for (int k = cx->never_null->first[i]; k < cx->never_null->first[i + 1]; k++) cx->never_null->is_set[k] = false;
}

static void forget_global_operand(const CheckCtx *cx, MirOperand op) {
    if (op.kind != MIR_OP_COPY || op.place.deref) return;
    forget_global(cx, find_global(cx, cx->body->locals[op.place.local].global));
}

// Whether the address that `st` puts in a temporary only becomes a pointer to `const`, as in
// `print(&hooks)`, so that nothing is stored through it
static bool is_const_address(const CheckCtx *cx, const MirStmt *st) {
    MirPlace to = st->assign.lhs;
    if (to.deref || to.field) return false;
    if (type_is_ptr_to_const(cx->body->locals[to.local].type)) return true;
    if (!cx->body->locals[to.local].is_temp) return false;
    for (uint32_t b = 0; b < cx->body->block_count; b++) {
        const MirBasicBlock *bb = &cx->body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *use = &bb->stmts[i];
            if (use->kind != MIR_STMT_ASSIGN || !stmt_mentions(use, to.local)) continue;
            if (!use->assign.lhs.deref && use->assign.lhs.local == to.local) continue;   // Set there
            if (use->assign.rhs.kind != MIR_RV_CAST || use->assign.lhs.deref ||
                !type_is_ptr_to_const(mir_place_type(cx->body, use->assign.lhs))) return false;
        }
        const MirTerminator *end = &bb->terminator;
        if (end->kind == MIR_TERM_RETURN && end->has_return_val && end->return_val.kind == MIR_OP_COPY &&
            end->return_val.place.local == to.local) return false;
    }
    return true;
}

// Drops the globals whose address `st` passes on: they may be set from anywhere
static void forget_global_addresses(const CheckCtx *cx, const MirStmt *st) {
    if (st->kind != MIR_STMT_ASSIGN) return;
    const MirRvalue *rhs = &st->assign.rhs;
    switch (rhs->kind) {
        case MIR_RV_USE:   forget_global_operand(cx, rhs->use); break;
        case MIR_RV_CAST:  forget_global_operand(cx, rhs->cast_from); break;
        case MIR_RV_UNARY: forget_global_operand(cx, rhs->unary.operand); break;
        case MIR_RV_REF:
            if (is_const_address(cx, st)) break;
            forget_global_operand(cx, (MirOperand){
                .kind = MIR_OP_COPY, .place = { .local = rhs->ref_place.local }
            });
            break;
        case MIR_RV_BINARY:
            forget_global_operand(cx, rhs->binary.lhs);
            forget_global_operand(cx, rhs->binary.rhs);
            break;
        case MIR_RV_VA_START:
        case MIR_RV_VA_ARG: forget_global_operand(cx, rhs->va_ap); break;
        case MIR_RV_CALL:
            for (int a = 0; a < rhs->call.arg_count; a++) forget_global_operand(cx, rhs->call.args[a]);
            break;
        case MIR_RV_GLOBAL_ADDR:
        case MIR_RV_FUNC_ADDR:
        case MIR_RV_ZERO:
            break;
    }
}

// The global that `st` stores to, if some pointer in it may never be null, or NULL
static const HirGlobal *never_null_store(const CheckCtx *cx, const MirStmt *st) {
    if (st->kind != MIR_STMT_ASSIGN || !st->assign.lhs.deref) return NULL;
    const HirGlobal *g = find_global(cx, cx->body->locals[st->assign.lhs.local].global);
    if (!g) return NULL;
    int i = (int)(g - cx->globals);
    for (int k = cx->never_null->first[i]; k < cx->never_null->first[i + 1]; k++) {
        if (cx->never_null->is_set[k]) return g;
    }
    return NULL;
}

// Drops the pointers that `st` stores to if the value may be null
static void forget_global_store(const CheckCtx *cx, bool *is_set, const SlotInfo *slots, const MirStmt *st) {
    const HirGlobal *g = never_null_store(cx, st);
    if (!g || slots[0].state == STATE_BOTTOM) return;
    const HirType *ty = mir_place_type(cx->body, st->assign.lhs);
    size_t lo = st->assign.lhs.field ? st->assign.lhs.field->offset : 0, hi = lo + (ty ? ty->size : 0);
    if (type_is_pointer(ty) && stored_null(cx, slots, st) == NULL_NONNULL) return;
    int i = (int)(g - cx->globals);
    for (int k = cx->never_null->first[i]; k < cx->never_null->first[i + 1]; k++) {
        size_t at = cx->never_null->offset[k];
        if (at < hi && lo < at + 8) is_set[k] = false;
    }
}

// The same for each store in `bb`, which starts with the slots in state `in`
static void forget_block_stores(const CheckCtx *cx, bool *is_set, const SlotInfo *in, const MirBasicBlock *bb) {
    uint32_t n = cx->t->n_slots + cx->n_global_ptrs;
    SlotInfo *cur = xmalloc(n * sizeof(SlotInfo));
    memcpy(cur, in, n * sizeof(SlotInfo));
    for (int s = 0; s < bb->stmt_count; s++) {
        forget_global_store(cx, is_set, cur, &bb->stmts[s]);
        transfer_with_globals(cx, cur, &bb->stmts[s]);
        if (stmt_is_noreturn(&bb->stmts[s])) memset(cur, 0, n * sizeof(SlotInfo));
    }
    free(cur);
}

// ----------------------------------------------------------------------------
// Pointers that are null together
// ----------------------------------------------------------------------------
//
// In `if (!head) head = tail = node; else tail->next = node;`, `tail` is not null in the
// `else` because it is set whenever `head` is. So for each two locals that are set to null
// somewhere, or tested, this keeps whether the second is not null if the first is not.
//
// Integer locals take part too, with "above 0" for "not null": after `if (!p && n) return;`,
// `p` is not null where `n` is above 0, as in `while (n > 0)` or `for (i = 0; i < n; i++)`.
// (For a signed `n`, "not 0" is not enough: after `if (!p && n > 0) return;`, `n` may be
// below 0 with `p` null.)

#define MAX_LINKED 64

typedef uint64_t LinkSet;   // Bit k: entry k of LinkedSlots
#define ALL_LINKED UINT64_MAX

// An error code works the other way: `p` is not null where `rc` is 0, after
// `if (!p) rc = NOMEM; else rc = fill(p);`. An integer tested for 0 gets a second entry for
// `!rc`, under the slot `NEG_SLOT(rc)`, which is not above 0 where `rc` is not 0, and the links
// of other entries then work for it.
#define NEG_SLOT(s) ((s) | 0x80000000u)

// A variable whose address is taken takes part as well, as in `rc = get(&p); if (rc) return rc;`.
// Such an integer is forgotten wherever something may set it unseen, and in the end makes no
// branch one that is not taken: another thread may set it. Such a pointer is trusted not to become null
// unseen, as everywhere (see escape_slot), but it may become set, so it implies nothing.

typedef struct {
    int count;
    uint32_t slot[MAX_LINKED];
    LinkSet ints;     // Bit k: `slot[k]` is an integer
    LinkSet nonneg;   // Bit k: an integer that is never below 0
    LinkSet negs;     // Bit k: `slot[k]` is `NEG_SLOT` of an integer: whether that one is 0
    LinkSet exposed;  // Bit k: the address of the variable is taken
    // Follow also the branches that `exposed` integers contradict. Only once all else is known:
    // before that, a branch may look so because not every path to it has been followed.
    bool takes_exposed;
    const MirBody *body;
} LinkedSlots;

// What a branch says about an integer
typedef enum {
    FACT_UNKNOWN = 0,
    FACT_ZERO,
    FACT_NONZERO,
    FACT_POS,       // Above 0
    FACT_NONPOS     // 0 or below
} IntFact;

#define MAX_ZERO_TESTS 8

typedef struct {
    uint32_t slot;
    IntFact if_true, if_false;   // On the `then` edge and on the `else` edge
} ZeroTest;

// Whether `slot` is an integer local that integer links can follow
static bool is_linkable_int(const CheckCtx *cx, uint32_t s) {
    if (s >= cx->t->n_locals) return false;
    const HirType *ty = cx->body->locals[s].type;
    return ty && hir_is_integer(ty);
}

// Whether `st` may set an integer local whose address is taken, other than by its name
static bool may_set_exposed_int(const CheckCtx *cx, const MirStmt *st) {
    if (st->kind != MIR_STMT_ASSIGN) return false;
    const MirRvalue *call = &st->assign.rhs;
    if (call->kind == MIR_RV_CALL) {
        if (call->call.atomic_op || find_flow(cx->flows, call) || !is_quiet_libc(call)) return true;
        for (int a = 0; a < call->call.arg_count; a++) {   // `printf("%n", &rc)`
            const HirType *ty = call->call.args[a].type;
            if (type_is_pointer(ty) && !type_is_ptr_to_const(ty)) return true;
        }
    }
    MirPlace lhs = st->assign.lhs;
    if (!lhs.deref || (lhs.local < cx->t->n_locals && cx->body->locals[lhs.local].global)) return false;
    const HirType *ty = mir_place_type(cx->body, lhs);   // An integer never holds a pointer
    return !ty || (ty->kind != HIR_TY_POINTER && ty->kind != HIR_TY_FLOAT && ty->kind != HIR_TY_DOUBLE);
}

static bool const_int(MirOperand op, long long *v) {
    if (op.kind != MIR_OP_CONST_INT) return false;
    *v = op.int_val;
    return true;
}

// Per local: an integer that is never negative, because it is only ever set to a constant that
// is not, or counted up: `for (int i = 0; i < n; i++)`. Only `int` and wider ones, whose
// overflow is undefined; a `short` wraps around to below 0.
static bool *find_never_negative(const MirBody *body, const SlotTable *t,
                                                           const bool *is_exposed) {
    bool *out = xcalloc(t->n_locals + 1, sizeof(bool));
    for (uint32_t l = 0; l < t->n_locals; l++) {
        const HirType *ty = body->locals[l].type;
        out[l] = ty && hir_is_integer(ty) && ty->size >= 4 && !body->locals[l].is_param && !is_exposed[l];
    }
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN) continue;
            uint32_t l = st->assign.lhs.local;
            if (l >= t->n_locals || !out[l]) continue;
            if (st->assign.lhs.deref || st->assign.lhs.field) { out[l] = false; continue; }
            const MirRvalue *rv = &st->assign.rhs;
            long long c;
            if (rv->kind == MIR_RV_USE && const_int(rv->use, &c) && c >= 0) continue;
            if (rv->kind == MIR_RV_BINARY && (rv->binary.op == TOKEN_PLUS_PLUS || rv->binary.op == TOKEN_PLUS_EQUAL ||
                                              rv->binary.op == TOKEN_PLUS) &&
                rv->binary.lhs.kind == MIR_OP_COPY && !rv->binary.lhs.place.deref && !rv->binary.lhs.place.field &&
                rv->binary.lhs.place.local == l && const_int(rv->binary.rhs, &c) && c >= 0) {
                continue;
            }
            out[l] = false;
        }
    }
    return out;
}

static bool is_never_negative(const CheckCtx *cx, MirOperand op) {
    long long c;
    if (const_int(op, &c)) return c >= 0;
    if (op.type && hir_is_integer(op.type) && op.type->is_unsigned) return true;
    return cx->never_negative && op.kind == MIR_OP_COPY && !op.place.deref && !op.place.field &&
           op.place.local < cx->t->n_locals && cx->never_negative[op.place.local];
}

// What `l < r` (or `l <= r` with `or_equal`) being true says about `l` and `r`
static void facts_of_less(const CheckCtx *cx, MirOperand l, MirOperand r, bool or_equal, bool is_unsigned,
                          IntFact *lf, IntFact *rf) {
    long long c;
    *lf = *rf = FACT_UNKNOWN;
    if (!or_equal) {
        if (is_unsigned || is_never_negative(cx, l)) *rf = FACT_POS;                // `0 <= l < r`
        if (const_int(r, &c)) {
            if (is_unsigned) *lf = c == 1 ? FACT_ZERO : FACT_UNKNOWN;                   // `l < 1`
            else if (c <= 1) *lf = FACT_NONPOS;                                       // `l < 1`
        }
    } else {
        if (const_int(l, &c) && (is_unsigned ? c != 0 : c >= 1)) *rf = FACT_POS;     // `1 <= r`
        if (const_int(r, &c)) {
            if (is_unsigned) *lf = c == 0 ? FACT_ZERO : FACT_UNKNOWN;                   // `l <= 0`
            else if (c <= 0) *lf = FACT_NONPOS;
        }
    }
}

// The value of a condition: 1 if `f` says it is not 0, 0 if it says it is, otherwise -1
static int truth_of(IntFact f) {
    return f == FACT_NONZERO || f == FACT_POS ? 1 : f == FACT_ZERO || f == FACT_NONPOS ? 0 : -1;
}

// What `f` about an integer says about whether it is 0, as `!x` (0 or 1)
static IntFact negated_fact(IntFact f) {
    int v = truth_of(f);
    return v == 1 ? FACT_ZERO : f == FACT_ZERO ? FACT_POS : FACT_UNKNOWN;   // Not 0 if only not above 0
}

// What `f` about the result of an integer cast from `from` to `to` says about its operand
static IntFact fact_through_cast(IntFact f, const HirType *from, const HirType *to) {
    if (to->kind == HIR_TY_BOOL) return truth_of(f) == 1 ? FACT_NONZERO : truth_of(f) == 0 ? FACT_ZERO : FACT_UNKNOWN;
    if (to->size < from->size) return FACT_UNKNOWN;
    bool keeps_sign = from->is_unsigned || !to->is_unsigned;
    switch (f) {
        case FACT_POS:    return keeps_sign ? FACT_POS : FACT_NONZERO;
        case FACT_NONPOS: return to->is_unsigned ? FACT_ZERO : !from->is_unsigned ? FACT_NONPOS : FACT_UNKNOWN;
        default:          return f;
    }
}

// Follows `op`, about which `if_true` holds on the `then` edge and `if_false` on the other, back
// through the statements of `bb` before `pos`, to the integer locals it says something about
static void collect_zero_tests(const CheckCtx *cx, const MirBasicBlock *bb, MirOperand op, int pos,
                               IntFact if_true, IntFact if_false, ZeroTest *out, int *n, int depth) {
    const MirBody *body = cx->body;
    const SlotTable *t = cx->t;
    if (depth > 8 || op.kind != MIR_OP_COPY || op.place.deref || op.place.field) return;
    if (if_true == FACT_UNKNOWN && if_false == FACT_UNKNOWN) return;
    uint32_t s = slot_of_place(t, op.place);
    if (s == NO_SLOT || slot_assigned_in(body, t, bb, s, pos, bb->stmt_count)) return;
    for (int i = pos; cx->is_exposed[s] && i < bb->stmt_count; i++) {
        if (may_set_exposed_int(cx, &bb->stmts[i])) return;
    }
    // A named variable, or a temporary set in an earlier block: `switch (len & 15)` tests the
    // temporary in one block per `case`
    bool is_named = s < t->n_locals && !body->locals[s].is_temp;
    if (is_linkable_int(cx, s)) {
        if (is_named || !slot_assigned_in(body, t, bb, s, 0, pos)) {
            if (*n < MAX_ZERO_TESTS) out[(*n)++] = (ZeroTest){ s, if_true, if_false };
            return;
        }
        // A copy of a variable that changes before the test, as in `while (n--)`: the copy
        // keeps what the variable implied
        for (int i = pos - 1; i >= 0; i--) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || slot_of_place(t, st->assign.lhs) != s) continue;
            const MirRvalue *rv = &st->assign.rhs;
            if (rv->kind == MIR_RV_USE && rv->use.kind == MIR_OP_COPY && !rv->use.place.deref && !rv->use.place.field &&
                *n < MAX_ZERO_TESTS) {
                out[(*n)++] = (ZeroTest){ s, if_true, if_false };
            }
            break;
        }
    }
    const IntFact facts[2] = { if_true, if_false };
    for (int i = pos - 1; i >= 0; i--) {
        const MirStmt *st = &bb->stmts[i];
        if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || slot_of_place(t, st->assign.lhs) != s) continue;
        MirRvalue rv = st->assign.rhs;
        // Per edge, and for up to two operands: what it says about them
        IntFact of[2][2] = {{FACT_UNKNOWN, FACT_UNKNOWN}, {FACT_UNKNOWN, FACT_UNKNOWN}};
        MirOperand ops[2] = {{0}};
        int n_ops = 0;
        switch (rv.kind) {
            case MIR_RV_USE:
                ops[n_ops++] = rv.use;
                for (int e = 0; e < 2; e++) of[e][0] = facts[e];
                break;
            case MIR_RV_CAST: {
                const HirType *from = rv.cast_from.type, *to = body->locals[s].type;
                if (!from || !to || !hir_is_integer(from) || !hir_is_integer(to)) break;
                ops[n_ops++] = rv.cast_from;
                for (int e = 0; e < 2; e++) of[e][0] = fact_through_cast(facts[e], from, to);
                break;
            }
            case MIR_RV_UNARY:
                if (rv.unary.op != TOKEN_BANG) break;
                ops[n_ops++] = rv.unary.operand;
                for (int e = 0; e < 2; e++) {
                    int v = truth_of(facts[e]);
                    of[e][0] = v == 1 ? FACT_ZERO : v == 0 ? FACT_NONZERO : FACT_UNKNOWN;
                }
                break;
            case MIR_RV_BINARY: {
                MirOperand l = rv.binary.lhs, r = rv.binary.rhs;
                TokenType o = rv.binary.op;
                long long c;
                bool is_unsigned = l.type && hir_is_integer(l.type) && l.type->is_unsigned;
                ops[0] = l;
                ops[1] = r;
                if (o == TOKEN_EQUAL_EQUAL || o == TOKEN_BANG_EQUAL) {
                    // `x == c`: true says `x` is c, false that it is not
                    int k = 0;
                    if (!const_int(r, &c)) {
                        if (!const_int(l, &c)) break;
                        k = 1;
                    }
                    IntFact eq = c == 0 ? FACT_ZERO : (is_unsigned || c > 0) ? FACT_POS : FACT_NONPOS;
                    IntFact ne = c == 0 ? FACT_NONZERO : FACT_UNKNOWN;
                    n_ops = 2;
                    for (int e = 0; e < 2; e++) {
                        int v = truth_of(facts[e]);
                        if (v >= 0) of[e][k] = (v == 1) == (o == TOKEN_EQUAL_EQUAL) ? eq : ne;
                    }
                } else if (o == TOKEN_LT || o == TOKEN_LT_EQUAL || o == TOKEN_GT || o == TOKEN_GT_EQUAL) {
                    // As `a < b` or `a <= b`, where false is `b <= a` or `b < a`
                    bool swap = o == TOKEN_GT || o == TOKEN_GT_EQUAL;
                    bool or_equal = o == TOKEN_LT_EQUAL || o == TOKEN_GT_EQUAL;
                    MirOperand a = swap ? r : l, bo = swap ? l : r;
                    IntFact at, bt, af, bf;
                    facts_of_less(cx, a, bo, or_equal, is_unsigned, &at, &bt);
                    facts_of_less(cx, bo, a, !or_equal, is_unsigned, &bf, &af);
                    n_ops = 2;
                    for (int e = 0; e < 2; e++) {
                        int v = truth_of(facts[e]);
                        if (v < 0) continue;
                        of[e][swap] = v ? at : af;
                        of[e][!swap] = v ? bt : bf;
                    }
                } else if (o == TOKEN_AMPERSAND || o == TOKEN_AMP_EQUAL || o == TOKEN_STAR || o == TOKEN_STAR_EQUAL ||
                           o == TOKEN_RSHIFT || o == TOKEN_RSHIFT_EQUAL || o == TOKEN_LSHIFT || o == TOKEN_LSHIFT_EQUAL ||
                           o == TOKEN_SLASH || o == TOKEN_SLASH_EQUAL || o == TOKEN_PERCENT || o == TOKEN_PERCENT_EQUAL) {
                    // Not 0 only if the left side is not, and for `&` and `*` the right side too
                    bool both = o == TOKEN_AMPERSAND || o == TOKEN_AMP_EQUAL || o == TOKEN_STAR || o == TOKEN_STAR_EQUAL;
                    n_ops = both ? 2 : 1;
                    for (int e = 0; e < 2; e++) {
                        if (truth_of(facts[e]) != 1) continue;
                        for (int k = 0; k < n_ops; k++) of[e][k] = FACT_NONZERO;
                    }
                } else if (o == TOKEN_PIPE || o == TOKEN_PIPE_EQUAL) {
                    // 0 only if both are
                    n_ops = 2;
                    for (int e = 0; e < 2; e++) {
                        if (facts[e] != FACT_ZERO) continue;
                        for (int k = 0; k < 2; k++) of[e][k] = FACT_ZERO;
                    }
                }
                break;
            }
            default:
                break;
        }
        for (int k = 0; k < n_ops; k++) collect_zero_tests(cx, bb, ops[k], i, of[0][k], of[1][k], out, n, depth + 1);
        return;   // Only the last definition before `pos` matters
    }
}

static int block_zero_tests(const CheckCtx *cx, const MirBasicBlock *bb, ZeroTest *out) {
    int n = 0;
    if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
        collect_zero_tests(cx, bb, bb->terminator.switch_int.cond, bb->stmt_count, FACT_NONZERO, FACT_ZERO, out, &n, 0);
    }
    return n;
}

typedef struct {
    LinkSet implies[MAX_LINKED];   // Bit `b` of entry `a`: if `a` is not null, neither is `b`
    // Bit `a`: entry `a` is surely null here, or an integer surely not above 0, so it implies
    // anything until it changes. In `p = n > 0 ? get(n) : NULL;`, setting `p` to null where
    // `n` is not above 0 keeps "`n` above 0 implies `p`" true, which the join then keeps.
    LinkSet never;
    // Bit `a`: what entry `a` implies also holds when it is below 0, so `n != 0` is enough, as in
    // `if (!p) n = 0; while (n--) use(p);`. Not where it was only known not to be above 0.
    LinkSet nz_ok;
} NullLinks;

// Entries that are never true imply anything
static void keep_never(const LinkedSlots *ls, NullLinks *links) {
    for (int a = 0; a < ls->count; a++) {
        if (links->never >> a & 1) links->implies[a] = ALL_LINKED;
    }
}

static int linked_index(const LinkedSlots *ls, uint32_t slot) {
    for (int k = 0; k < ls->count; k++) {
        if (ls->slot[k] == slot) return k;
    }
    return -1;
}

static void add_linked(LinkedSlots *ls, uint32_t s, bool is_int) {
    int k = 0;
    while (k < ls->count && ls->slot[k] != s) k++;
    if (k < ls->count || ls->count == MAX_LINKED) return;
    if (is_int) ls->ints |= (LinkSet)1 << k;
    ls->slot[ls->count++] = s;
}

// `!s` for each integer from entry `from` on that is tested for 0, with the tests turned
// around. `if (rc)` says on its `else` edge that `!rc` is above 0.
static void add_negated(const CheckCtx *cx, LinkedSlots *out, int from, ZeroTest (*ztests)[MAX_ZERO_TESTS],
                        int *n_ztests) {
    for (int k = from, n = out->count; k < n; k++) {
        if (!(out->ints >> k & 1) || out->count == MAX_LINKED) continue;
        uint32_t s = out->slot[k];
        bool is_tested = false;
        for (uint32_t b = 0; b < cx->body->block_count && !is_tested; b++) {
            for (int j = 0; j < n_ztests[b]; j++) is_tested = is_tested || ztests[b][j].slot == s;
        }
        if (!is_tested) continue;
        int x = out->count;
        add_linked(out, NEG_SLOT(s), true);
        out->nonneg |= (LinkSet)1 << x;
        out->negs |= (LinkSet)1 << x;
        out->exposed |= (out->exposed >> k & 1) << x;
        for (uint32_t b = 0; b < cx->body->block_count; b++) {
            for (int j = 0, nz = n_ztests[b]; j < nz && n_ztests[b] < MAX_ZERO_TESTS; j++) {
                if (ztests[b][j].slot != s) continue;
                ztests[b][n_ztests[b]++] = (ZeroTest){ NEG_SLOT(s), negated_fact(ztests[b][j].if_true),
                                                       negated_fact(ztests[b][j].if_false) };
            }
        }
    }
}

static void add_exposed(LinkedSlots *ls, uint32_t s, bool is_int) {
    int n = ls->count;
    add_linked(ls, s, is_int);
    if (ls->count > n) ls->exposed |= (LinkSet)1 << n;
}

static bool int_slot_nonneg(const CheckCtx *cx, uint32_t s) {
    const HirType *ty = cx->body->locals[s].type;
    return ty->is_unsigned || ty->kind == HIR_TY_BOOL || (cx->never_negative && cx->never_negative[s]);
}

// Whether the path from block `b` ends without joining another: `if (!p) return 0;`
static bool is_dead_end(const MirBody *body, MirBlockId b) {
    for (int k = 0; k < 8; k++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            if (stmt_is_noreturn(&bb->stmts[i])) return true;
        }
        if (bb->terminator.kind == MIR_TERM_RETURN) return true;
        if (bb->terminator.kind != MIR_TERM_GOTO) return false;
        b = bb->terminator.goto_target;
    }
    return false;
}

// `ztests` and `n_ztests` get each block's tests of integers.
static LinkedSlots find_linked_slots(const CheckCtx *cx, ZeroTest (*ztests)[MAX_ZERO_TESTS], int *n_ztests) {
    LinkedSlots out = { .body = cx->body };
    // Pointers set to null: variables, then the temporaries of `n > 0 ? get(n) : NULL`
    for (int temps = 0; temps < 2; temps++) {
        for (uint32_t b = 0; b < cx->body->block_count; b++) {
            const MirBasicBlock *bb = &cx->body->blocks[b];
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) continue;
                uint32_t s = st->assign.lhs.local;
                if (st->assign.rhs.kind != MIR_RV_USE || !is_null_const(st->assign.rhs.use) || out.count == MAX_LINKED ||
                    cx->body->locals[s].is_temp != (temps == 1) || !slot_is_pointer(cx->body, cx->t, s) ||
                    cx->is_exposed[s]) continue;
                add_linked(&out, s, false);
            }
        }
    }
    // And the variables those are copied to: `p` in `int *p = n > 0 ? get(n) : NULL;`
    for (int before = -1; before != out.count;) {
        before = out.count;
        for (uint32_t b = 0; b < cx->body->block_count; b++) {
            const MirBasicBlock *bb = &cx->body->blocks[b];
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) continue;
                const MirRvalue *rv = &st->assign.rhs;
                uint32_t s = st->assign.lhs.local;
                if (rv->kind != MIR_RV_USE || rv->use.kind != MIR_OP_COPY || rv->use.place.deref || rv->use.place.field ||
                    linked_index(&out, rv->use.place.local) < 0 || (out.ints >> linked_index(&out, rv->use.place.local) & 1) ||
                    !slot_is_pointer(cx->body, cx->t, s) || cx->is_exposed[s]) continue;
                add_linked(&out, s, false);
            }
        }
    }
    // Pointers tested for null, with the integers tested for 0, which may tell about them
    bool any_int = false;
    for (uint32_t b = 0; b < cx->body->block_count; b++) {
        ZeroTest *zt = ztests[b];
        int nz = n_ztests[b] = block_zero_tests(cx, &cx->body->blocks[b], zt);
        for (int k = 0; k < nz; k++) {
            any_int = true;
            if (cx->is_exposed[zt[k].slot]) continue;   // Below
            add_linked(&out, zt[k].slot, true);
            int x = linked_index(&out, zt[k].slot);
            if (x >= 0 && int_slot_nonneg(cx, zt[k].slot)) out.nonneg |= (LinkSet)1 << x;
        }
    }
    // And the integers whose value they take: in `bool ok = t && t->kind == 1;`, `ok` is a copy
    // of a temporary that is set to 0 or 1 on each path
    for (int before = -1; any_int && before != out.count;) {
        before = out.count;
        for (uint32_t b = 0; b < cx->body->block_count; b++) {
            const MirBasicBlock *bb = &cx->body->blocks[b];
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) continue;
                int x = linked_index(&out, st->assign.lhs.local);
                if (x < 0 || !(out.ints >> x & 1)) continue;
                const MirRvalue *rv = &st->assign.rhs;
                MirOperand from = rv->kind == MIR_RV_USE ? rv->use : rv->kind == MIR_RV_CAST ? rv->cast_from
                                                                    : (MirOperand){ .kind = MIR_OP_CONST_INT };
                if (from.kind != MIR_OP_COPY || from.place.deref || from.place.field) continue;
                uint32_t y = from.place.local;
                if (!is_linkable_int(cx, y) || cx->is_exposed[y] || linked_index(&out, y) >= 0) continue;
                add_linked(&out, y, true);
                int k = linked_index(&out, y);
                if (k >= 0 && int_slot_nonneg(cx, y)) out.nonneg |= (LinkSet)1 << k;
            }
        }
    }
    if (any_int) {
        // Only the pointers that are still used after their null side joins the other
        for (uint32_t b = 0; b < cx->body->block_count; b++) {
            const MirBasicBlock *bb = &cx->body->blocks[b];
            NullTest tests[MAX_NULL_TESTS];
            int n = block_null_tests(cx, bb, tests);
            for (int k = 0; k < n; k++) {
                uint32_t s = tests[k].slot;
                MirBlockId null_bb = tests[k].nonnull_if_true ? bb->terminator.switch_int.else_bb
                                                              : bb->terminator.switch_int.then_bb;
                if (s < cx->t->n_locals && !cx->body->locals[s].is_temp && !cx->is_exposed[s] &&
                    !is_dead_end(cx->body, null_bb)) {
                    add_linked(&out, s, false);
                }
            }
        }
    }
    // After the others, so that they take no room from them
    if (any_int) add_negated(cx, &out, 0, ztests, n_ztests);
    // Last, the variables whose address is taken: integers tested for 0, and pointers set to
    // null or tested, which those may tell about
    int first_exposed = out.count;
    for (uint32_t b = 0; b < cx->body->block_count; b++) {
        for (int k = 0, nz = n_ztests[b]; k < nz; k++) {
            uint32_t s = ztests[b][k].slot;
            if ((s & NEG_SLOT(0)) || !cx->is_exposed[s]) continue;
            add_exposed(&out, s, true);
            int x = linked_index(&out, s);
            if (x >= 0 && int_slot_nonneg(cx, s)) out.nonneg |= (LinkSet)1 << x;
        }
    }
    add_negated(cx, &out, first_exposed, ztests, n_ztests);
    for (uint32_t b = 0; b < cx->body->block_count && any_int; b++) {
        const MirBasicBlock *bb = &cx->body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) continue;
            uint32_t s = st->assign.lhs.local;
            if (cx->is_exposed[s] && st->assign.rhs.kind == MIR_RV_USE && is_null_const(st->assign.rhs.use) &&
                slot_is_pointer(cx->body, cx->t, s)) add_exposed(&out, s, false);
        }
        NullTest tests[MAX_NULL_TESTS];
        int n = block_null_tests(cx, bb, tests);
        for (int k = 0; k < n; k++) {
            uint32_t s = tests[k].slot;
            if (s < cx->t->n_locals && cx->is_exposed[s]) add_exposed(&out, s, false);
        }
    }
    LinkSet all = out.count == MAX_LINKED ? ALL_LINKED : ((LinkSet)1 << out.count) - 1;
    if (out.ints == all || out.count < 2) out.count = 0;   // No pointer to tell about
    if (out.count == 0) out.ints = out.negs = out.exposed = 0;
    return out;
}

// On an edge where `tests` say an integer is not above 0, it being above 0 implies anything;
// where they say it is above 0, the pointers it implies are not null. Returns false if the edge
// cannot be taken: the integer is above 0 on it, but surely not on every path that reaches it.
static bool apply_zero_tests(const LinkedSlots *ls, NullLinks *links, SlotInfo *edge, const ZeroTest *tests, int n,
                             bool then_edge) {
    for (int k = 0; k < n; k++) {
        int a = linked_index(ls, tests[k].slot);
        if (a < 0) continue;
        IntFact f = then_edge ? tests[k].if_true : tests[k].if_false;
        if (f == FACT_ZERO || f == FACT_NONPOS) {
            links->implies[a] = ALL_LINKED;
            links->never |= (LinkSet)1 << a;
            if (f == FACT_ZERO) links->nz_ok |= (LinkSet)1 << a;
            else links->nz_ok &= ~((LinkSet)1 << a);
            continue;
        }
        bool nonzero_will_do = (ls->nonneg >> a & 1) || (links->nz_ok >> a & 1);
        if (f != FACT_POS && !(f == FACT_NONZERO && nonzero_will_do)) continue;
        if (links->never >> a & 1) {
            if (ls->takes_exposed && (ls->exposed >> a & 1)) continue;
            return false;
        }
        for (int b = 0; b < ls->count; b++) {
            links->implies[b] |= (LinkSet)1 << a;
            if (!(links->implies[a] >> b & 1) || (ls->ints >> b & 1)) continue;
            SlotInfo *si = &edge[ls->slot[b]];
            if (si->state == STATE_BOTTOM || si->null != NULL_MAYBE) continue;
            si->null = NULL_NONNULL;
            si->null_span = 0;
            si->null_fn = NULL;
            si->null_ptr = 0;
            si->null_src = 0;
        }
    }
    return true;
}

static bool is_surely_null(const SlotInfo *si) { return si->state == STATE_INIT && si->null == NULL_IS; }
static bool is_surely_set(const SlotInfo *si) { return si->state != STATE_BOTTOM && si->state != STATE_UNINIT &&
                                                       si->state != STATE_MAYBE_UNINIT && si->null == NULL_NONNULL; }

// Adds what the state of the pointers themselves says
static void links_from_state(const LinkedSlots *ls, NullLinks *links, const SlotInfo *slots) {
    LinkSet set = 0;
    for (int k = 0; k < ls->count; k++) {
        if (!(ls->ints >> k & 1)) set |= (LinkSet)is_surely_set(&slots[ls->slot[k]]) << k;
    }
    for (int k = 0; k < ls->count; k++) {
        if (ls->ints >> k & 1) {
            links->implies[k] |= set;   // What its state says is not kept
        } else if (ls->exposed >> k & 1) {
            links->implies[k] = set | (LinkSet)1 << k;   // It may become set unseen
        } else if (is_surely_null(&slots[ls->slot[k]])) {
            links->implies[k] = ALL_LINKED;
            links->never |= (LinkSet)1 << k;
        } else {
            links->implies[k] |= set;
        }
    }
}

// The operands of `rv` that are not 0 if its result is not: both sides of `a & b`, the left
// side of `a >> 2` or `a % 4`, the value of a widening cast. Returns how many.
static int nonzero_operands(const MirBody *body, uint32_t x, const MirRvalue *rv, MirOperand out[2]) {
    if (rv->kind == MIR_RV_CAST) {
        const HirType *from = rv->cast_from.type, *to = body->locals[x].type;
        if (!from || !to || !hir_is_integer(from) || !hir_is_integer(to) ||
            (to->kind != HIR_TY_BOOL && to->size < from->size)) return 0;
        out[0] = rv->cast_from;
        return 1;
    }
    if (rv->kind != MIR_RV_BINARY) return 0;
    out[0] = rv->binary.lhs;
    out[1] = rv->binary.rhs;
    switch (rv->binary.op) {
        case TOKEN_AMPERSAND: case TOKEN_AMP_EQUAL: case TOKEN_STAR: case TOKEN_STAR_EQUAL:
            return 2;
        case TOKEN_RSHIFT: case TOKEN_RSHIFT_EQUAL: case TOKEN_LSHIFT: case TOKEN_LSHIFT_EQUAL:
        case TOKEN_SLASH: case TOKEN_SLASH_EQUAL: case TOKEN_PERCENT: case TOKEN_PERCENT_EQUAL:
            return 1;
        default:
            return 0;
    }
}

static void links_transfer_inner(const LinkedSlots *ls, NullLinks *links, const SlotTable *t, const SlotInfo *after,
                                 const MirStmt *st) {
    bool is_dead = st->kind == MIR_STMT_STORAGE_DEAD;
    if (!is_dead && (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field)) return;
    int x = linked_index(ls, is_dead ? st->dead_local : st->assign.lhs.local), y = -1;
    if (x < 0) return;
    if (!is_dead && (ls->ints >> x & 1)) {
        LinkSet bit = (LinkSet)1 << x;
        long long c;
        // It may not be above 0 now: nothing implies that it is
        for (int a = 0; a < ls->count; a++) if (a != x) links->implies[a] &= ~bit;
        if (st->assign.rhs.kind == MIR_RV_USE && const_int(st->assign.rhs.use, &c)) {
            bool is_pos = (ls->nonneg >> x & 1) ? c != 0 : c > 0;
            links->implies[x] = is_pos ? bit : ALL_LINKED;
            if (!is_pos) links->never |= bit;
            links->nz_ok = c >= 0 ? links->nz_ok | bit : links->nz_ok & ~bit;
            if (is_pos) {
                for (int a = 0; a < ls->count; a++) links->implies[a] |= bit;
                links_from_state(ls, links, after);   // The pointers set here, as `t` in `t && ...`
            }
            return;
        }
        if (!(st->assign.rhs.kind == MIR_RV_USE && st->assign.rhs.use.kind == MIR_OP_COPY &&
              !st->assign.rhs.use.place.deref)) {
            // If it is above 0, some operands are not 0, and what those imply holds if they
            // are never below 0: `x &= 31`, `t = len & 15`. A cast that keeps the sign keeps
            // the value above 0.
            MirOperand ops[2];
            int n_ops = nonzero_operands(ls->body, ls->slot[x], &st->assign.rhs, ops);
            LinkSet keep = 0;
            bool is_self = false, nz_ok = true;
            bool keeps_sign = false;
            if (st->assign.rhs.kind == MIR_RV_CAST) {
                const HirType *from = st->assign.rhs.cast_from.type, *to = ls->body->locals[ls->slot[x]].type;
                keeps_sign = to->kind != HIR_TY_BOOL && (from->is_unsigned || !to->is_unsigned);
            }
            for (int k = 0; k < n_ops; k++) {
                if (ops[k].kind != MIR_OP_COPY || ops[k].place.deref || ops[k].place.field) continue;
                uint32_t s = slot_of_place(t, ops[k].place);
                int y = linked_index(ls, s);
                if (y < 0 || !(keeps_sign || (ls->nonneg >> y & 1))) continue;
                // If it is not 0, nor are these operands: what they imply holds where they do
                nz_ok = nz_ok && (links->nz_ok >> y & 1);
                if (y == x) is_self = true;
                else keep |= (links->implies[y] & ~bit) | (LinkSet)1 << y;
            }
            links->implies[x] = (is_self ? links->implies[x] : 0) | keep | bit;
            links->nz_ok = nz_ok ? links->nz_ok | bit : links->nz_ok & ~bit;
            links_from_state(ls, links, after);
            return;
        }
    }
    if (!is_dead && st->assign.rhs.kind == MIR_RV_USE && st->assign.rhs.use.kind == MIR_OP_COPY &&
        !st->assign.rhs.use.place.deref) {
        y = linked_index(ls, slot_of_place(t, st->assign.rhs.use.place));
    }
    if (x == y) return;
    LinkSet bit = (LinkSet)1 << x;
    if (y >= 0) links->implies[x] = links->implies[y] | (LinkSet)1 << y;
    else links->implies[x] = 0;
    bool nz_ok = y < 0 || (links->nz_ok >> y & 1);
    links->nz_ok = nz_ok ? links->nz_ok | bit : links->nz_ok & ~bit;
    for (int a = 0; a < ls->count; a++) {
        bool is_linked = a == y || (y >= 0 && (links->implies[a] >> y & 1));
        if (a != x) links->implies[a] = is_linked ? links->implies[a] | bit : links->implies[a] & ~bit;
    }
    links->implies[x] |= bit;
    if (!is_dead) links_from_state(ls, links, after);
}

// Updates entry `nx`, `!rc`, for `st`, which sets `rc` (or ends it) and has led to `after`
static void neg_transfer(const CheckCtx *cx, const LinkedSlots *ls, NullLinks *links, const SlotInfo *after, const MirStmt *st, int nx) {
    LinkSet bit = (LinkSet)1 << nx;
    long long c;
    links->never &= ~bit;
    links->nz_ok |= bit;
    for (int a = 0; a < ls->count; a++) if (a != nx) links->implies[a] &= ~bit;   // It may not be 0 now
    links->implies[nx] = bit;
    if (st->kind == MIR_STMT_STORAGE_DEAD) return;
    NonZero v = nonzero_rvalue(cx->flows, cx->nonzero, &st->assign.rhs, cx->body->locals[st->assign.lhs.local].type);
    if (v.holds && v.params == 0) {
        links->implies[nx] = ALL_LINKED;   // `rc` is not 0: its being 0 implies anything
        links->never |= bit;
        return;
    }
    if (st->assign.rhs.kind == MIR_RV_USE && const_int(st->assign.rhs.use, &c)) {
        for (int a = 0; a < ls->count; a++) links->implies[a] |= bit;   // It is 0, whatever else holds
    }
    links_from_state(ls, links, after);   // What is set where it gets its value
}

// Forgets the integers that `st`, which has led to the state `after`, may set unseen
static void forget_exposed_ints(const CheckCtx *cx, const LinkedSlots *ls, NullLinks *links, const SlotInfo *after,
                                const MirStmt *st) {
    LinkSet gone = ls->exposed & ls->ints;
    if (!gone || !may_set_exposed_int(cx, st)) return;
    links->never &= ~gone;
    links->nz_ok |= gone;
    for (int a = 0; a < ls->count; a++) {
        if (gone >> a & 1) links->implies[a] = (LinkSet)1 << a;
        else links->implies[a] &= ~gone;
    }
    links_from_state(ls, links, after);
    keep_never(ls, links);
}

// Updates `links` for `st`, which has led to the state `after`
static void links_transfer(const CheckCtx *cx, const LinkedSlots *ls, NullLinks *links, const SlotInfo *after,
                           const MirStmt *st) {
    const SlotTable *t = cx->t;
    if (ls->count == 0) return;
    forget_exposed_ints(cx, ls, links, after, st);
    bool is_dead = st->kind == MIR_STMT_STORAGE_DEAD;
    if (!is_dead && (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field)) return;
    int x = linked_index(ls, is_dead ? st->dead_local : st->assign.lhs.local);
    if (x < 0) return;
    int nx = ls->negs ? linked_index(ls, NEG_SLOT(ls->slot[x])) : -1;
    if (nx >= 0) neg_transfer(cx, ls, links, after, st, nx);
    // It changes. A copy of what is never true is not true either, nor a cast of an integer that
    // is 0 for sure: one never below 0 and not above it.
    bool copies_never = false;
    if (!is_dead) {
        const MirRvalue *rv = &st->assign.rhs;
        bool is_cast = rv->kind == MIR_RV_CAST;
        MirOperand from = rv->kind == MIR_RV_USE ? rv->use : is_cast ? rv->cast_from
                                                            : (MirOperand){ .kind = MIR_OP_CONST_INT };
        int y = from.kind == MIR_OP_COPY && !from.place.deref && !from.place.field
                    ? linked_index(ls, slot_of_place(t, from.place)) : -1;
        copies_never = y >= 0 && (links->never >> y & 1) && (!is_cast || ((ls->ints >> y & 1) && (ls->nonneg >> y & 1)));
    }
    links->never &= ~((LinkSet)1 << x);
    links_transfer_inner(ls, links, t, after, st);
    if (copies_never) links->never |= (LinkSet)1 << x;
    keep_never(ls, links);
}

// On the edge where `tests` say that some pointers are not null, neither are those linked to them
static void apply_links(const LinkedSlots *ls, const NullLinks *links, SlotInfo *edge, const NullTest *tests, int n,
                        bool then_edge) {
    for (int k = 0; k < n; k++) {
        int a = linked_index(ls, tests[k].slot);
        if (a < 0 || tests[k].nonnull_if_true != then_edge) continue;
        for (int b = 0; b < ls->count; b++) {
            if (ls->negs >> b & 1) continue;   // Not a slot
            SlotInfo *si = &edge[ls->slot[b]];
            if (!(links->implies[a] >> b & 1) || si->state == STATE_BOTTOM || si->null != NULL_MAYBE) continue;
            si->null = NULL_NONNULL;
            si->null_span = 0;
            si->null_fn = NULL;
            si->null_ptr = 0;
            si->null_src = 0;
        }
    }
}

// Updates `dst_in`, what holds where an edge leads, with what holds on the edge, given the tests
// that decide it. Returns whether that changed `dst_in`. Sets `*dead` if the edge cannot be taken.
static bool links_on_edge(const LinkedSlots *ls, const NullLinks *links, SlotInfo *edge,
                                                    const NullTest *tests, int n_tests, const ZeroTest *ztests,
                                                    int n_ztests, bool then_edge, NullLinks *dst_in, bool *dead) {
    apply_links(ls, links, edge, tests, n_tests, then_edge);
    NullLinks to = *links;
    if (ls->ints && !apply_zero_tests(ls, &to, edge, ztests, n_ztests, then_edge)) {
        *dead = true;
        return false;
    }
    links_from_state(ls, &to, edge);
    keep_never(ls, &to);
    bool changed = false;
    for (int a = 0; a < ls->count; a++) {
        if (!(dst_in->implies[a] & ~to.implies[a])) continue;
        dst_in->implies[a] &= to.implies[a];
        changed = true;
    }
    if (dst_in->never & ~to.never) {
        dst_in->never &= to.never;
        changed = true;
    }
    if (dst_in->nz_ok & ~to.nz_ok) {
        dst_in->nz_ok &= to.nz_ok;
        changed = true;
    }
    return changed;
}

// Per slot: whether the address of its variable is taken, so that it can change unseen
static bool *find_exposed_slots(const MirBody *body, const SlotTable *t, uint32_t n_slots) {
    bool *out = xcalloc(n_slots, sizeof(bool));
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirRvalue *rhs = &bb->stmts[i].assign.rhs;
            if (bb->stmts[i].kind != MIR_STMT_ASSIGN || rhs->kind != MIR_RV_REF || rhs->ref_place.deref) continue;
            uint32_t l = rhs->ref_place.local;
            out[l] = true;
            for (uint32_t f = 0; f < t->count[l]; f++) out[t->first[l] + f] = true;
        }
    }
    return out;
}

// Final diagnostic pass over `cx->body`, from the converged states `in_state` (`n_slots` per
// block).
static void report_body(const MirModule *mir, CheckCtx *cx, const SlotInfo *in_state,
                                                  uint32_t n_slots) {
    const MirBody *body = cx->body;
    BorrowCk *bc = borrow_ck_new(body, cx->t, mir->flows, cx->diag);
    SlotInfo *cur = xmalloc(n_slots * sizeof(SlotInfo));
    for (uint32_t b = 0; b < body->block_count; b++) {
        memcpy(cur, &in_state[(size_t)b * n_slots], n_slots * sizeof(SlotInfo));
        borrow_begin_block(bc, b);

        const MirBasicBlock *bb = &body->blocks[b];
        for (int s = 0; s < bb->stmt_count; s++) {
            borrow_check_stmt(bc, b, s, cur);
            check_global_store(cx, cur, b, s);
            transfer_with_globals(cx, cur, &bb->stmts[s]);
            if (stmt_is_noreturn(&bb->stmts[s])) memset(cur, 0, n_slots * sizeof(SlotInfo));
        }
        check_terminator(cx, cur, &bb->terminator);
    }
    free(cur);
    borrow_ck_free(bc);
}

// The global pointers that `st` may set to null itself, in `cur` as it is before `st`
static void summarize_store(const CheckCtx *cx, const SlotInfo *cur, const MirStmt *st, uint64_t *stores) {
    if (st->kind != MIR_STMT_ASSIGN || !st->assign.lhs.deref || st->assign.lhs.local >= cx->t->n_locals) return;
    InternedStr symbol = cx->body->locals[st->assign.lhs.local].global;
    if (!symbol) return;
    const GlobalFacts *facts = cx->facts;
    const HirType *ty = mir_place_type(cx->body, st->assign.lhs);
    size_t lo = st->assign.lhs.field ? st->assign.lhs.field->offset : 0;
    if (type_is_pointer(ty)) {
        uint32_t id = facts_find(facts, symbol, lo);
        if (id != NO_GLOBAL && stored_null(cx, cur, st) != NULL_NONNULL) bit_set(stores, id);
        return;
    }
    size_t hi = lo + (ty ? ty->size : SIZE_MAX / 2);   // A whole struct, say
    for (uint32_t id = facts_first(facts, symbol); id < facts->count && facts->symbol[id] == symbol; id++) {
        if (facts->offset[id] < hi && lo < facts->offset[id] + 8) bit_set(stores, id);
    }
}

// What block `bb`, which starts in state `in`, does to the global pointers: see GlobalSummary
static void summarize_block(const CheckCtx *cx, const SlotInfo *in, const MirBasicBlock *bb, GlobalSummary *out) {
    const GlobalFacts *facts = cx->facts;
    uint32_t n = cx->t->n_slots + cx->n_global_ptrs, w = facts->words;
    SlotInfo *cur = xmalloc(n * sizeof(SlotInfo));
    memcpy(cur, in, n * sizeof(SlotInfo));
    uint64_t *here = xmalloc(w * sizeof(uint64_t));
    const uint64_t *entry = facts->entry + (size_t)cx->body_index * w;
    const uint64_t *may_null = facts->may_null + (size_t)cx->body_index * w;
    for (int s = 0; s < bb->stmt_count; s++) {
        const MirStmt *st = &bb->stmts[s];
        if (cur[0].state == STATE_BOTTOM) break;   // Not reached
        int callee = st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_CALL
                     ? facts_callee(facts, &st->assign.rhs) : -1;
        if (callee >= 0 && !facts->is_root[callee]) {
            // What this body does not read keeps its state at entry, unless the body may change it
            for (uint32_t i = 0; i < w; i++) here[i] = entry[i] & ~may_null[i];
            for (uint32_t k = 0; k < cx->n_global_ptrs; k++) {
                uint32_t id = cx->global_ptrs[k].id;
                if (id == NO_GLOBAL) continue;
                here[id >> 6] &= ~((uint64_t)1 << (id & 63));
                if (cur[cx->t->n_slots + k].null == NULL_NONNULL) bit_set(here, id);
            }
            uint64_t *to = out->entry + (size_t)callee * w;
            for (uint32_t i = 0; i < w; i++) to[i] &= here[i];
        }
        summarize_store(cx, cur, st, out->stores);
        transfer_with_globals(cx, cur, st);
        if (stmt_is_noreturn(st)) memset(cur, 0, n * sizeof(SlotInfo));
    }
    if (bb->terminator.kind == MIR_TERM_RETURN && cur[0].state != STATE_BOTTOM) {
        for (uint32_t i = 0; i < w; i++) here[i] = entry[i] & ~may_null[i];
        for (uint32_t k = 0; k < cx->n_global_ptrs; k++) {
            uint32_t id = cx->global_ptrs[k].id;
            if (id == NO_GLOBAL) continue;
            here[id >> 6] &= ~((uint64_t)1 << (id & 63));
            if (cur[cx->t->n_slots + k].null == NULL_NONNULL) bit_set(here, id);
        }
        for (uint32_t i = 0; i < w; i++) out->exit[i] &= here[i];
    }
    free(here);
    free(cur);
}

// Whether every value that `cx->body` returns is never null, from the converged states
// `in_state` (`n_slots` per block); `cur` is room for one block's
static bool returns_nonnull_value(const CheckCtx *cx, const SlotInfo *in_state, uint32_t n_slots, SlotInfo *cur) {
    const MirBody *body = cx->body;
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        if (bb->terminator.kind != MIR_TERM_RETURN || !bb->terminator.has_return_val) continue;
        memcpy(cur, in_state + (size_t)b * n_slots, n_slots * sizeof(SlotInfo));
        for (int s = 0; s < bb->stmt_count && cur[0].state != STATE_BOTTOM; s++) {
            transfer_with_globals(cx, cur, &bb->stmts[s]);
            if (stmt_is_noreturn(&bb->stmts[s])) memset(cur, 0, n_slots * sizeof(SlotInfo));
        }
        if (cur[0].state == STATE_BOTTOM) continue;   // Not reached
        MirOperand rv = bb->terminator.return_val;
        uint32_t s = rv.kind == MIR_OP_COPY ? slot_of_place(cx->t, rv.place) : NO_SLOT;
        if (s == NO_SLOT || cur[s].null != NULL_NONNULL) return false;
    }
    return true;
}

// Checks `body`. With `never_null_out`, reports nothing, and only clears the entries of the
// global pointers that `body` may set to null. With `summary`, reports nothing either, and
// only fills it in. With `returns_nonnull`, reports nothing, and only sets it to whether the
// value the function returns is never null.
static void mir_check_body(const MirModule *mir, const MirBody *body, DiagEngine *diag, const NeverNull *never_null,
                           bool *never_null_out, const GlobalFacts *facts, int body_index, GlobalSummary *summary,
                           bool *returns_nonnull) {
    uint32_t n_blocks = body->block_count;
    if (n_blocks == 0 || body->local_count == 0) return;

    SlotTable table = slot_table_build(body);
    SpanTable spans = {0};
    CheckCtx cx = {
        .body = body,
        .t = &table,
        .diag = diag,
        .flows = mir->flows,
        .globals = mir->globals,
        .global_count = mir->global_count,
        .never_null = never_null,
        .emit_errors = false,
        .spans = &spans,
        .facts = facts,
        .body_index = body_index
    };
    uint32_t n_global_ptrs = 0;
    GlobalPtr *global_ptrs = find_global_ptrs(body, mir->globals, mir->global_count, &n_global_ptrs);
    cx.n_global_ptrs = n_global_ptrs;
    cx.global_ptrs = global_ptrs;
    for (uint32_t k = 0; facts && k < cx.n_global_ptrs; k++) {
        if (!global_ptrs[k].in_union) global_ptrs[k].id = facts_find(facts, global_ptrs[k].symbol, global_ptrs[k].offset);
    }

    uint32_t n_slots = table.n_slots + cx.n_global_ptrs;
    cx.reported = xcalloc(n_slots, sizeof(bool));
    cx.null_reported = xcalloc(n_slots, sizeof(bool));
    bool *is_exposed = find_exposed_slots(body, &table, n_slots);
    cx.is_exposed = is_exposed;
    bool *never_negative = find_never_negative(body, &table, is_exposed);
    cx.never_negative = never_negative;
    ZeroTest (*ztests)[MAX_ZERO_TESTS] = xmalloc(n_blocks * sizeof(*ztests));
    int *n_ztests = xmalloc(n_blocks * sizeof(int));
    LinkedSlots linked = find_linked_slots(&cx, ztests, n_ztests);
    NonZero *nonzero = NULL;
    if (linked.negs) {
        bool *wanted = xcalloc(body->local_count + 1, sizeof(bool));
        for (int k = 0; k < linked.count; k++) {
            if (linked.negs >> k & 1) wanted[linked.slot[k] & ~NEG_SLOT(0)] = true;
        }
        nonzero = find_nonzero_locals(cx.flows, body, wanted);
        free(wanted);
    }
    cx.nonzero = nonzero;
    NullLinks *links_in = linked.count ? xmalloc(n_blocks * sizeof(NullLinks)) : NULL, links = {0};
    if (links_in) {
        memset(links_in, 0xff, n_blocks * sizeof(NullLinks));
        links.nz_ok = ALL_LINKED;   // Nothing is implied yet
        links_in[0] = links;
    }
    // Each block's state at its start. What leaves a block goes into its successors' at once,
    // so the iteration ends when no block's start changes.
    SlotInfo *in_state = xcalloc((size_t)n_blocks * n_slots, sizeof(SlotInfo));   // n_slots per block
    SlotInfo *cur = xmalloc(n_slots * sizeof(SlotInfo)), *edge = xmalloc(n_slots * sizeof(SlotInfo));

    // Entry block `bb0`: parameters, aggregates and struct fields start INIT, scalars UNINIT
    uint64_t freed_params = 0;
    for (int k = 0; k < cx.flows->count; k++) {
        if (cx.flows->items[k].body == body) freed_params = cx.flows->items[k].freed;
    }
    for (uint32_t l = 0; l < n_slots; l++) {
        bool init = true;
        if (l < table.n_locals) {
            HirType *ty = body->locals[l].type;
            bool is_aggregate = ty && (ty->kind == HIR_TY_ARRAY || ty->kind == HIR_TY_STRUCT);
            init = body->locals[l].is_param || is_aggregate;
        }
        in_state[l].state = init ? STATE_INIT : STATE_UNINIT;
        // A parameter that the function may free is its own, as `malloc` memory is: storing it
        // somewhere moves it, so it cannot be freed while still kept there
        int index = l < table.n_locals && body->locals[l].is_param ? param_index(body, l) : 64;
        if (index < 64 && (freed_params >> index & 1)) {
            in_state[l].prov = PROV_HEAP;
            in_state[l].param_owned = 1;
        }
        if (l >= table.n_slots) {
            // Not null if it is so at every call of the function
            uint32_t id = global_ptrs[l - table.n_slots].id;
            bool set = facts && id != NO_GLOBAL && bit_get(facts->entry + (size_t)body_index * facts->words, id);
            in_state[l].null = set ? NULL_NONNULL : NULL_MAYBE;
        }
    }

    // Iterate forward dataflow until fixed point across all loops & branches. Only blocks that a
    // path reaches are followed: a `case` body may come before the test that leads to it, and
    // running its assignments on no state at all would set some slots, say `p` to maybe null,
    // while the others stay unreachable, and joins never take that back.
    bool *reached = xcalloc(n_blocks + 1, sizeof(bool));
    reached[0] = true;
    bool changed = true;
    while (changed) {
        changed = false;

        for (uint32_t b = 0; b < n_blocks; b++) {
            if (!reached[b]) continue;
            memcpy(cur, in_state + (size_t)b * n_slots, n_slots * sizeof(SlotInfo));

            const MirBasicBlock *bb = &body->blocks[b];
            if (links_in) links = links_in[b];
            bool ends = false;   // Nothing after `exit(1)` runs
            for (int s = 0; s < bb->stmt_count && !ends; s++) {
                transfer_with_globals(&cx, cur, &bb->stmts[s]);
                if (links_in) links_transfer(&cx, &linked, &links, cur, &bb->stmts[s]);
                if (stmt_is_noreturn(&bb->stmts[s])) {
                    memset(cur, 0, n_slots * sizeof(SlotInfo));
                    ends = true;
                }
            }
            if (ends) continue;

            // Propagate the state at the end of the block into its successors
            MirBlockId succs[2];
            int succ_count = 0;
            if (bb->terminator.kind == MIR_TERM_GOTO) {
                succs[succ_count++] = bb->terminator.goto_target;
            } else if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
                succs[succ_count++] = bb->terminator.switch_int.then_bb;
                succs[succ_count++] = bb->terminator.switch_int.else_bb;
            }

            NullTest tests[MAX_NULL_TESTS];
            int n_tests = block_null_tests(&cx, bb, tests);

            for (int k = 0; k < succ_count; k++) {
                MirBlockId dst = succs[k];
                memcpy(edge, cur, n_slots * sizeof(SlotInfo));
                if (n_tests > 0 && !apply_null_tests(&cx, edge, tests, n_tests, k == 0, bb->terminator.span)) continue;
                bool dead = false;
                if (links_in && edge[0].state != STATE_BOTTOM &&
                    links_on_edge(&linked, &links, edge, tests, n_tests, ztests[b], n_ztests[b], k == 0, &links_in[dst],
                                  &dead)) {
                    changed = true;
                }
                if (dead) continue;   // Its test contradicts what holds on every path to it
                if (!reached[dst]) {
                    reached[dst] = true;
                    changed = true;
                }
                for (uint32_t l = 0; l < n_slots; l++) {
                    if (memcmp(&edge[l], &in_state[(size_t)dst * n_slots + l], sizeof(SlotInfo)) == 0) continue;   // Most of them
                    SlotInfo joined = join_slot(in_state[(size_t)dst * n_slots + l], edge[l]);
                    if (memcmp(&joined, &in_state[(size_t)dst * n_slots + l], sizeof(SlotInfo)) != 0) {
                        in_state[(size_t)dst * n_slots + l] = joined;
                        changed = true;
                    }
                }
            }
        }
        if (!changed && linked.exposed && !linked.takes_exposed) linked.takes_exposed = changed = true;
    }

    if (never_null_out || summary || returns_nonnull) {
        if (returns_nonnull) *returns_nonnull = returns_nonnull_value(&cx, in_state, n_slots, cur);
        for (uint32_t b = 0; b < n_blocks && !returns_nonnull; b++) {
            if (never_null_out) forget_block_stores(&cx, never_null_out, in_state + (size_t)b * n_slots, &body->blocks[b]);
            else summarize_block(&cx, in_state + (size_t)b * n_slots, &body->blocks[b], summary);
        }
        free(in_state);
        free(cur);
        free(edge);
        free(spans.spans);
        free(spans.slots);
        free(cx.reported);
        free(cx.null_reported);
        free(is_exposed);
        free(never_negative);
        free(nonzero);
        free(ztests);
        free(n_ztests);
        free(links_in);
        free(reached);
        free(global_ptrs);
        slot_table_free(&table);
        return;
    }

    cx.emit_errors = true;
    report_body(mir, &cx, in_state, n_slots);
    free(in_state);
    free(cur);
    free(edge);
    free(spans.spans);
    free(spans.slots);
    free(cx.reported);
    free(cx.null_reported);
    free(is_exposed);
    free(never_negative);
    free(nonzero);
    free(ztests);
    free(n_ztests);
    free(links_in);
    free(reached);
    free(global_ptrs);
    slot_table_free(&table);
}

// Lists the pointers in a value of type `ty` at byte `offset`, or only counts them if `out`
// is NULL. Those in unions and arrays are left out.
static int list_pointers(const HirType *ty, size_t offset, size_t *out) {
    if (type_is_pointer(ty)) {
        if (out) *out = offset;
        return 1;
    }
    int n = 0;
    if (ty->kind != HIR_TY_STRUCT || !ty->struct_def || ty->struct_def->is_union) return 0;
    for (int i = 0; i < ty->struct_def->field_count; i++) {
        const HirField *f = &ty->struct_def->fields[i];
        n += list_pointers(f->type, offset + f->offset, out ? out + n : NULL);
    }
    return n;
}

static bool starts_set(const HirGlobal *g, size_t offset) {
    for (int k = 0; k < g->init_count; k++) {
        const HirConstInit *init = &g->inits[k];
        if (init->offset == offset) return init->kind != HIR_INIT_INT || init->int_val != 0;
    }
    return false;
}

// Finds the pointers in `static` variables that are never null: they start out set, and
// nothing in the file may store null in them. The caller frees the lists.
static NeverNull find_never_null(const MirModule *mir, DiagEngine *diag) {
    int n = mir->global_count, count = 0;
    NeverNull never = { .first = xmalloc(((size_t)n + 1) * sizeof(int)) };
    for (int i = 0; i < n; i++) {
        const HirGlobal *g = &mir->globals[i];
        never.first[i] = count;
        if (g->is_static && !g->is_extern && g->init_count > 0) count += list_pointers(g->type, 0, NULL);
    }
    never.first[n] = count;
    never.offset = xcalloc((size_t)count + 1, sizeof(size_t));
    never.is_set = xcalloc((size_t)count + 1, sizeof(bool));
    if (count == 0) return never;
    for (int i = 0; i < n; i++) {
        if (never.first[i] == never.first[i + 1]) continue;
        list_pointers(mir->globals[i].type, 0, never.offset + never.first[i]);
        for (int k = never.first[i]; k < never.first[i + 1]; k++) {
            never.is_set[k] = starts_set(&mir->globals[i], never.offset[k]);
        }
    }

    // `T **where = &pointer;`
    CheckCtx all = { .globals = mir->globals, .global_count = n, .never_null = &never };
    for (int i = 0; i < n; i++) {
        const HirGlobal *g = &mir->globals[i];
        for (int k = 0; k < g->init_count; k++) {
            if (g->inits[k].kind == HIR_INIT_ADDR) forget_global(&all, find_global(&all, g->inits[k].str_val));
        }
    }
    bool *stores = xcalloc((size_t)mir->body_count + 1, sizeof(bool));
    for (int i = 0; i < mir->body_count; i++) {
        const MirBody *body = mir->bodies[i];
        CheckCtx cx = all;
        cx.body = body;
        for (uint32_t b = 0; b < body->block_count; b++) {
            for (int s = 0; s < body->blocks[b].stmt_count; s++) {
                const MirStmt *st = &body->blocks[b].stmts[s];
                forget_global_addresses(&cx, st);
                stores[i] = stores[i] || never_null_store(&cx, st);
            }
        }
    }

    // One such pointer may be set from another, so go on until none is dropped
    for (bool changed = true; changed;) {
        NeverNull before = never;
        before.is_set = xmalloc((size_t)count);
        memcpy(before.is_set, never.is_set, (size_t)count);
        for (int i = 0; i < mir->body_count; i++) {
            if (stores[i]) mir_check_body(mir, mir->bodies[i], diag, &before, never.is_set, NULL, -1, NULL, NULL);
        }
        changed = memcmp(before.is_set, never.is_set, (size_t)count) != 0;
        free(before.is_set);
    }
    free(stores);
    return never;
}

// ----------------------------------------------------------------------------
// Global pointers across functions
// ----------------------------------------------------------------------------
//
// `if (!(buf = malloc(n))) return 1; parse();` in `main` checks `buf` for `parse()` and
// everything it calls. A function that only this file calls starts with what holds at every
// call of it, and a call may only set to null the pointers that the function sets to null, or
// one that it calls. Code outside the file changes only the pointers whose address is passed
// on, and those that the functions it can call (by address) may set to null.
//
// A file that defines `main` is taken to be the whole program: no other file calls its
// functions or sets its global variables.

// What a statement does to the global pointers, for the flow that needs no dataflow of slots
typedef enum {
    GEV_CALL,          // Calls `callees[arg]`
    GEV_OUTSIDE,       // Calls code outside the file, or through a pointer
    GEV_THROUGH,       // Stores through a pointer, or calls a library function that may
    GEV_STORE,         // Sets pointer number `arg`
    GEV_NORETURN       // Never comes back
} GlobalEventKind;

typedef struct {
    uint32_t kind;
    uint32_t arg;
} GlobalEvent;

typedef struct {
    int *callees;          // The bodies of this file that it calls by name, each once
    int n_callees;
    bool calls_outside;    // It calls code outside the file, or through a pointer
    bool stores_through;   // It stores pointers through pointers other than a global's address
    bool needs_dataflow;   // It sets one of the global pointers to a value that may be null
    GlobalEvent *events;   // In order, block by block
    uint32_t *first_event; // Per block, and one more at the end
} BodyGlobalUse;

static int compare_names(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int compare_ptr_ids(const void *a, const void *b) {
    const InternedStr *x = a, *y = b;
    return (uintptr_t)*x < (uintptr_t)*y ? -1 : (uintptr_t)*x > (uintptr_t)*y;
}

// The names of functions and globals that the files checked together refer to: a call, an
// address, or a use of a global, also in a global's initializer
typedef struct NameUses {
    InternedStr *names;   // Sorted
    int *module;          // Per name: the one file that refers to it, or -1 for several
    int count;
} NameUses;

typedef struct {
    InternedStr name;
    int module;
} NameUse;

static int compare_name_uses(const void *a, const void *b) {
    return compare_ptr_ids(&((const NameUse *)a)->name, &((const NameUse *)b)->name);
}

static void add_name_use(NameUse **uses, size_t *n, size_t *cap, InternedStr name, int module) {
    if (!name) return;
    if (*n == *cap) {
        *cap *= 2;
        *uses = xrealloc(*uses, *cap * sizeof(NameUse));
    }
    (*uses)[(*n)++] = (NameUse){ name, module };
}

static NameUses *find_name_uses(MirModule *const *mods, int mod_count) {
    size_t n = 0, cap = 256;
    NameUse *uses = xmalloc(cap * sizeof(NameUse));
    for (int m = 0; m < mod_count; m++) {
        const MirModule *mir = mods[m];
        for (int i = 0; i < mir->body_count; i++) {
            const MirBody *body = mir->bodies[i];
            for (uint32_t l = 0; l < body->local_count; l++) add_name_use(&uses, &n, &cap, body->locals[l].global, m);
            for (uint32_t b = 0; b < body->block_count; b++) {
                for (int s = 0; s < body->blocks[b].stmt_count; s++) {
                    const MirStmt *st = &body->blocks[b].stmts[s];
                    if (st->kind != MIR_STMT_ASSIGN) continue;
                    const MirRvalue *rhs = &st->assign.rhs;
                    if (rhs->kind == MIR_RV_CALL && !rhs->call.is_indirect) add_name_use(&uses, &n, &cap, rhs->call.func_name, m);
                    if (rhs->kind == MIR_RV_CALL && rhs->call.link_name) add_name_use(&uses, &n, &cap, rhs->call.link_name, m);
                    if (rhs->kind == MIR_RV_GLOBAL_ADDR || rhs->kind == MIR_RV_FUNC_ADDR) {
                        add_name_use(&uses, &n, &cap, rhs->global_name, m);
                    }
                }
            }
        }
        for (int i = 0; i < mir->global_count; i++) {
            const HirGlobal *g = &mir->globals[i];
            for (int k = 0; k < g->init_count; k++) {
                if (g->inits[k].kind == HIR_INIT_ADDR) add_name_use(&uses, &n, &cap, g->inits[k].str_val, m);
            }
        }
        for (int i = 0; i < mir->alias_count; i++) add_name_use(&uses, &n, &cap, mir->aliases[i].target, m);
    }
    if (n > 0) qsort(uses, n, sizeof(NameUse), compare_name_uses);
    NameUses *out = xmalloc(sizeof(NameUses));
    out->names = xmalloc((n + 1) * sizeof(InternedStr));
    out->module = xmalloc((n + 1) * sizeof(int));
    out->count = 0;
    for (size_t i = 0; i < n; i++) {
        int last = out->count - 1;
        if (last >= 0 && out->names[last] == uses[i].name) {
            if (out->module[last] != uses[i].module) out->module[last] = -1;
            continue;
        }
        out->names[out->count] = uses[i].name;
        out->module[out->count++] = uses[i].module;
    }
    free(uses);
    return out;
}

static void free_name_uses(NameUses *uses) {
    free(uses->names);
    free(uses->module);
    free(uses);
}

// Whether a file other than number `module` refers to `name`
static bool used_elsewhere(const NameUses *uses, int module, InternedStr name) {
    if (!uses || !name || uses->count == 0) return false;
    InternedStr *at = bsearch(&name, uses->names, (size_t)uses->count, sizeof(InternedStr), compare_ptr_ids);
    return at && uses->module[at - uses->names] != module;
}

typedef struct {
    InternedStr symbol;
    size_t offset;
} GlobalPtrKey;

static int compare_keys(const void *a, const void *b) {
    const GlobalPtrKey *x = a, *y = b;
    if (x->symbol != y->symbol) return (uintptr_t)x->symbol < (uintptr_t)y->symbol ? -1 : 1;
    return x->offset < y->offset ? -1 : x->offset > y->offset;
}

// Functions that are only declared have a body with no statements and no end
static bool is_defined_body(const MirBody *b) {
    return b->block_count > 0 && b->blocks[0].terminator.kind != MIR_TERM_NONE;
}

static bool rows_differ(const uint64_t *a, const uint64_t *b, const uint64_t *mask, uint32_t w) {
    for (uint32_t k = 0; k < w; k++) {
        if ((a[k] ^ b[k]) & mask[k]) return true;
    }
    return false;
}

// may_null of every body, from the pointers that each sets to null itself
static void spread_may_null(GlobalFacts *f, const MirModule *mir, const BodyGlobalUse *use,
                            const bool *from_outside, const uint64_t *stores) {
    uint32_t w = f->words;
    for (bool changed = true; changed;) {
        changed = false;
        memcpy(f->outside, f->escaped, w * sizeof(uint64_t));
        for (int i = 0; i < mir->body_count; i++) {
            if (!from_outside[i]) continue;
            for (uint32_t k = 0; k < w; k++) f->outside[k] |= f->may_null[(size_t)i * w + k];
        }
        for (int i = 0; i < mir->body_count; i++) {
            uint64_t *m = f->may_null + (size_t)i * w;
            for (uint32_t k = 0; k < w; k++) {
                uint64_t v = stores[(size_t)i * w + k] | m[k];
                if (use[i].stores_through) v |= f->escaped[k];
                if (use[i].calls_outside) v |= f->outside[k];
                for (int c = 0; c < use[i].n_callees; c++) v |= f->may_null[(size_t)use[i].callees[c] * w + k];
                if (v != m[k]) {
                    m[k] = v;
                    changed = true;
                }
            }
        }
    }
}

// Works out GlobalFacts. Returns false if there is nothing to know.
// `uses` is of the files checked together, of which this is number `module`, or NULL
static bool find_global_facts(const MirModule *mir, DiagEngine *diag, const NeverNull *never_null,
                              const NameUses *uses, int module, GlobalFacts *f) {
    int n_bodies = mir->body_count;
    *f = (GlobalFacts){0};
    CheckCtx all = { .globals = mir->globals, .global_count = mir->global_count, .flows = mir->flows };

    // The pointers that functions read
    size_t n_keys = 0, cap = 64;
    GlobalPtrKey *keys = xmalloc(cap * sizeof(GlobalPtrKey));
    bool *reads = xcalloc((size_t)n_bodies + 1, sizeof(bool));
    size_t *first_key = xmalloc(((size_t)n_bodies + 1) * sizeof(size_t));
    for (int i = 0; i < n_bodies; i++) {
        uint32_t n;
        GlobalPtr *ptrs = find_global_ptrs(mir->bodies[i], mir->globals, mir->global_count, &n);
        first_key[i] = n_keys;
        for (uint32_t k = 0; k < n; k++) {
            if (ptrs[k].in_union) continue;
            if (n_keys == cap) {
                cap *= 2;
                keys = xrealloc(keys, cap * sizeof(GlobalPtrKey));
            }
            keys[n_keys++] = (GlobalPtrKey){ ptrs[k].symbol, ptrs[k].offset };
            reads[i] = true;
        }
        free(ptrs);
    }
    first_key[n_bodies] = n_keys;
    if (n_keys == 0) {
        free(keys);
        free(reads);
        free(first_key);
        return false;
    }
    GlobalPtrKey *body_keys = xmalloc(n_keys * sizeof(GlobalPtrKey));   // In body order
    memcpy(body_keys, keys, n_keys * sizeof(GlobalPtrKey));
    qsort(keys, n_keys, sizeof(GlobalPtrKey), compare_keys);
    uint32_t count = 0;
    for (size_t k = 0; k < n_keys; k++) {
        if (count == 0 || compare_keys(&keys[k], &keys[count - 1]) != 0) keys[count++] = keys[k];
    }
    uint32_t w = (count + 63) / 64;
    f->count = count;
    f->words = w;
    f->symbol = xmalloc(count * sizeof(InternedStr));
    f->offset = xmalloc(count * sizeof(size_t));
    for (uint32_t k = 0; k < count; k++) {
        f->symbol[k] = keys[k].symbol;
        f->offset[k] = keys[k].offset;
    }
    free(keys);
    // The pointers each body has slots for: only facts about these need its dataflow
    uint64_t *tracked = xcalloc((size_t)n_bodies * w + 1, sizeof(uint64_t));
    for (int i = 0; i < n_bodies; i++) {
        for (size_t k = first_key[i]; k < first_key[i + 1]; k++) {
            uint32_t id = facts_find(f, body_keys[k].symbol, body_keys[k].offset);
            if (id != NO_GLOBAL) bit_set(tracked + (size_t)i * w, id);
        }
    }
    free(body_keys);
    free(first_key);

    bool whole = false;
    for (int i = 0; i < n_bodies; i++) {
        const MirBody *b = mir->bodies[i];
        if (is_defined_body(b) && !b->is_static && strcmp(b->name, "main") == 0) whole = true;
    }
    // Of files checked together, the others may use what they name of this one
    #define OUTSIDE_SEES(x) (!(x)->is_static && (!whole || used_elsewhere(uses, module, (x)->name) || \
                                                  used_elsewhere(uses, module, (x)->link_name)))

    // Calls by name
    f->names = xmalloc(((size_t)n_bodies + 1) * sizeof(InternedStr));
    f->name_body = xmalloc(((size_t)n_bodies + 1) * sizeof(int));
    for (int i = 0; i < n_bodies; i++) {
        const MirBody *b = mir->bodies[i];
        if (is_defined_body(b) && !b->is_weak) f->names[f->n_names++] = b->name;
    }
    qsort(f->names, (size_t)f->n_names, sizeof(InternedStr), compare_ptr_ids);
    for (int i = 0; i < n_bodies; i++) {
        const MirBody *b = mir->bodies[i];
        if (!is_defined_body(b) || b->is_weak) continue;
        InternedStr *at = bsearch(&b->name, f->names, (size_t)f->n_names, sizeof(InternedStr), compare_ptr_ids);
        f->name_body[at - f->names] = i;
    }

    // Functions outside the file that call none of its code
    f->quiet = xmalloc(64 * sizeof(InternedStr));
    int cap_quiet = 64;
    for (int i = 0; i < n_bodies; i++) {
        const MirBody *body = mir->bodies[i];
        for (uint32_t b = 0; b < body->block_count; b++) {
            for (int s = 0; s < body->blocks[b].stmt_count; s++) {
                const MirStmt *st = &body->blocks[b].stmts[s];
                if (st->kind != MIR_STMT_ASSIGN || st->assign.rhs.kind != MIR_RV_CALL) continue;
                const MirRvalue *rhs = &st->assign.rhs;
                if (rhs->call.is_indirect || facts_callee(f, rhs) >= 0) continue;
                if (!calls_no_program_code(rhs)) continue;
                if (f->n_quiet == cap_quiet) {
                    cap_quiet *= 2;
                    f->quiet = xrealloc(f->quiet, (size_t)cap_quiet * sizeof(InternedStr));
                }
                f->quiet[f->n_quiet++] = rhs->call.func_name;
            }
        }
    }
    qsort(f->quiet, (size_t)f->n_quiet, sizeof(InternedStr), compare_ptr_ids);

    // Globals whose address is passed on, and functions whose address is taken
    bool *escaped = xcalloc((size_t)mir->global_count + 1, sizeof(bool));
    size_t n_addressed = 0, cap_addressed = 64;
    const char **addressed = xmalloc(cap_addressed * sizeof(char *));
    #define ADD_ADDRESSED(name) do { \
        if (n_addressed == cap_addressed) { \
            cap_addressed *= 2; \
            addressed = xrealloc(addressed, cap_addressed * sizeof(char *)); \
        } \
        addressed[n_addressed++] = (name); \
    } while (0)
    for (int i = 0; i < mir->global_count; i++) {
        const HirGlobal *g = &mir->globals[i];
        if (g->is_extern || OUTSIDE_SEES(g)) escaped[i] = true;
        for (int k = 0; k < g->init_count; k++) {
            if (g->inits[k].kind != HIR_INIT_ADDR) continue;
            const HirGlobal *to = find_global(&all, g->inits[k].str_val);
            if (to) escaped[to - mir->globals] = true;
            else ADD_ADDRESSED(g->inits[k].str_val);
        }
    }
    for (int i = 0; i < mir->alias_count; i++) {
        const HirGlobal *to = find_global(&all, mir->aliases[i].target);
        if (to) escaped[to - mir->globals] = true;
        else ADD_ADDRESSED(mir->aliases[i].target);
    }
    BodyGlobalUse *use = xcalloc((size_t)n_bodies + 1, sizeof(BodyGlobalUse));
    uint64_t *stores = xcalloc((size_t)n_bodies * w + 1, sizeof(uint64_t));   // Set to what may be null
    CheckCtx cx = all;   // Owns `escaped` from here on
    cx.escaped_globals = escaped;
    for (int i = 0; i < n_bodies; i++) {
        const MirBody *body = mir->bodies[i];
        BodyGlobalUse *u = &use[i];
        cx.body = body;
        int cap_callees = 0;
        uint32_t n_events = 0, cap_events = 0;
        u->first_event = xmalloc(((size_t)body->block_count + 1) * sizeof(uint32_t));
        #define ADD_EVENT(k, a) do { \
            if (n_events == cap_events) { \
                cap_events = cap_events ? cap_events * 2 : 16; \
                u->events = xrealloc(u->events, cap_events * sizeof(GlobalEvent)); \
            } \
            u->events[n_events++] = (GlobalEvent){ (k), (a) }; \
        } while (0)
        for (uint32_t b = 0; b < body->block_count; b++) {
            u->first_event[b] = n_events;
            for (int s = 0; s < body->blocks[b].stmt_count; s++) {
                const MirStmt *st = &body->blocks[b].stmts[s];
                if (st->kind != MIR_STMT_ASSIGN) continue;
                forget_global_addresses(&cx, st);
                const MirRvalue *rhs = &st->assign.rhs;
                if (rhs->kind == MIR_RV_FUNC_ADDR) ADD_ADDRESSED(rhs->global_name);
                if (rhs->kind == MIR_RV_CALL && !leaves_globals_alone(&cx, rhs)) {
                    int callee = rhs->call.atomic_op ? -1 : facts_callee(f, rhs);
                    if (callee >= 0) {
                        int c = 0;
                        while (c < u->n_callees && u->callees[c] != callee) c++;
                        if (c == u->n_callees) {
                            if (u->n_callees == cap_callees) {
                                cap_callees = cap_callees ? cap_callees * 2 : 8;
                                u->callees = xrealloc(u->callees, (size_t)cap_callees * sizeof(int));
                            }
                            u->callees[u->n_callees++] = callee;
                        }
                        ADD_EVENT(GEV_CALL, (uint32_t)c);
                    } else if (!rhs->call.atomic_op && is_quiet_outside_call(f, rhs)) {
                        u->stores_through = true;
                        ADD_EVENT(GEV_THROUGH, 0);
                    } else {
                        u->calls_outside = true;
                        if (rhs->call.atomic_op) u->stores_through = true;
                        ADD_EVENT(GEV_OUTSIDE, 0);
                    }
                }
                MirPlace lhs = st->assign.lhs;
                if (lhs.deref && lhs.local < body->local_count) {
                    InternedStr symbol = body->locals[lhs.local].global;
                    const HirType *ty = mir_place_type(body, lhs);
                    if (symbol) {
                        size_t lo = lhs.field ? lhs.field->offset : 0;
                        if (type_is_pointer(ty)) {
                            uint32_t id = facts_find(f, symbol, lo);
                            if (id != NO_GLOBAL) {
                                u->needs_dataflow = true;
                                ADD_EVENT(GEV_STORE, id);
                            }
                        } else {   // A whole struct, say: what it sets may be null
                            size_t hi = lo + (ty ? ty->size : SIZE_MAX / 2);
                            for (uint32_t id = facts_first(f, symbol); id < count && f->symbol[id] == symbol; id++) {
                                if (f->offset[id] >= hi || lo >= f->offset[id] + 8) continue;
                                bit_set(stores + (size_t)i * w, id);
                                ADD_EVENT(GEV_STORE, id);
                            }
                        }
                    } else if (!ty || ty->kind == HIR_TY_POINTER || ty->kind == HIR_TY_STRUCT || ty->kind == HIR_TY_ARRAY) {
                        u->stores_through = true;
                        ADD_EVENT(GEV_THROUGH, 0);
                    }
                }
                if (stmt_is_noreturn(st)) ADD_EVENT(GEV_NORETURN, 0);
            }
        }
        u->first_event[body->block_count] = n_events;
        #undef ADD_EVENT
        if (!is_defined_body(body)) u->needs_dataflow = false;
    }
    #undef ADD_ADDRESSED
    free(reads);
    if (n_addressed > 0) qsort(addressed, n_addressed, sizeof(char *), compare_names);

    // The functions that may run first, and those that code outside the file may call. One
    // that nothing calls counts as running first too: it is checked as if it were called.
    f->is_root = xcalloc((size_t)n_bodies + 1, sizeof(bool));
    bool *from_outside = xcalloc((size_t)n_bodies + 1, sizeof(bool)), *called = xcalloc((size_t)n_bodies + 1, sizeof(bool));
    for (int i = 0; i < n_bodies; i++) {
        for (int c = 0; c < use[i].n_callees; c++) {
            if (use[i].callees[c] != i) called[use[i].callees[c]] = true;
        }
    }
    for (int i = 0; i < n_bodies; i++) {
        const MirBody *b = mir->bodies[i];
        bool taken = n_addressed > 0 &&
                     (bsearch(&b->name, addressed, n_addressed, sizeof(char *), compare_names) ||
                      (b->link_name && bsearch(&b->link_name, addressed, n_addressed, sizeof(char *), compare_names)));
        from_outside[i] = taken || b->is_weak || OUTSIDE_SEES(b);
        f->is_root[i] = from_outside[i] || !called[i] || strcmp(b->name, "main") == 0 || b->is_constructor ||
                        b->is_destructor;
    }
    #undef OUTSIDE_SEES
    free(called);
    free(addressed);

    f->escaped = xcalloc(w, sizeof(uint64_t));
    for (uint32_t k = 0; k < count; k++) {
        const HirGlobal *g = find_global(&all, f->symbol[k]);
        if (!g || cx.escaped_globals[g - mir->globals]) bit_set(f->escaped, k);
    }
    free(cx.escaped_globals);

    // From the most that may be known, down to what is. A body that sets global pointers runs
    // its dataflow again only when what that depends on has changed.
    size_t size = (size_t)n_bodies * w, n_edges = 0;
    size_t *first_edge = xmalloc(((size_t)n_bodies + 1) * sizeof(size_t));
    for (int i = 0; i < n_bodies; i++) {
        first_edge[i] = n_edges;
        n_edges += (size_t)use[i].n_callees;
    }
    first_edge[n_bodies] = n_edges;
    f->outside = xcalloc(w, sizeof(uint64_t));
    f->entry = xmalloc((size + 1) * sizeof(uint64_t));
    f->may_null = xcalloc(size + 1, sizeof(uint64_t));
    f->exit = xmalloc((size + 1) * sizeof(uint64_t));
    #define ROW(set, i) ((set) + (size_t)(i) * w)
    #define ONES(p, n) memset((p), 0xff, (size_t)(n) * w * sizeof(uint64_t))
    ONES(f->exit, n_bodies);
    for (int i = 0; i < n_bodies; i++) memset(ROW(f->entry, i), f->is_root[i] ? 0 : 0xff, w * sizeof(uint64_t));
    uint64_t *calls = xmalloc((n_edges * w + 1) * sizeof(uint64_t));   // At the calls of each callee
    ONES(calls, n_edges);
    uint64_t *full_exit = xmalloc((size + 1) * sizeof(uint64_t)), *full_calls = xmalloc((n_edges * w + 1) * sizeof(uint64_t));
    ONES(full_exit, n_bodies);
    ONES(full_calls, n_edges);
    uint64_t *static_stores = xmalloc((size + 1) * sizeof(uint64_t));
    memcpy(static_stores, stores, size * sizeof(uint64_t));
    // What one body's dataflow works out: `entry` holds, per callee, what is set at its calls
    GlobalSummary one = { .entry = xmalloc((size + 1) * sizeof(uint64_t)) };
    uint64_t *old = xmalloc((size + 1) * sizeof(uint64_t));
    // What each dataflow ran with: its entry, its callees' may_null and exit, and outside
    uint64_t *seen_entry = xcalloc(size + 1, sizeof(uint64_t)), *seen_outside = xcalloc(size + 1, sizeof(uint64_t));
    uint64_t *seen_may_null = xcalloc(n_edges * w + 1, sizeof(uint64_t)), *seen_exit = xcalloc(n_edges * w + 1, sizeof(uint64_t));
    bool *has_run = xcalloc((size_t)n_bodies + 1, sizeof(bool));
    uint32_t max_blocks = 1;
    for (int i = 0; i < n_bodies; i++) {
        if (mir->bodies[i]->block_count > max_blocks) max_blocks = mir->bodies[i]->block_count;
    }
    uint64_t *in = xmalloc(((size_t)max_blocks * w + 1) * sizeof(uint64_t)), *cur = xmalloc((w + 1) * sizeof(uint64_t));
    int max_callees = 0;
    for (int i = 0; i < n_bodies; i++) {
        if (use[i].n_callees > max_callees) max_callees = use[i].n_callees;
    }
    uint64_t *old_calls = xmalloc(((size_t)max_callees * w + 1) * sizeof(uint64_t));

    // Callees before their callers, so that what a body leaves set reaches its callers at once
    int *order = xmalloc(((size_t)n_bodies + 1) * sizeof(int)), n_order = 0;
    {
        int *stack = xmalloc(((size_t)n_bodies + 1) * 2 * sizeof(int)), top = 0;
        bool *seen = xcalloc((size_t)n_bodies + 1, sizeof(bool));
        for (int r = 0; r < n_bodies; r++) {
            if (seen[r]) continue;
            seen[r] = true;
            stack[top++] = r;
            stack[top++] = 0;
            while (top > 0) {
                int i = stack[top - 2], *next = &stack[top - 1];
                if (*next < use[i].n_callees) {
                    int c = use[i].callees[(*next)++];
                    if (!seen[c]) {
                        seen[c] = true;
                        stack[top++] = c;
                        stack[top++] = 0;
                    }
                    continue;
                }
                order[n_order++] = i;
                top -= 2;
            }
        }
        free(stack);
        free(seen);
    }

    bool settled = false;
    for (int round = 0; round < 64 && !settled; round++) {
        memset(f->may_null, 0, size * sizeof(uint64_t));
        spread_may_null(f, mir, use, from_outside, stores);

        // The flow of facts through calls, which needs no dataflow of slots, until it settles
        for (bool moved = true; moved;) {
            moved = false;
            for (int o = 0; o < n_order; o++) {
                int i = order[o];
                const MirBody *body = mir->bodies[i];
                const BodyGlobalUse *u = &use[i];
                if (!is_defined_body(body)) {
                    memcpy(ROW(f->exit, i), ROW(f->entry, i), w * sizeof(uint64_t));   // Never runs here
                    continue;
                }
                uint64_t *exit = ROW(f->exit, i), *at = calls + first_edge[i] * w;
                memcpy(old, exit, w * sizeof(uint64_t));
                memcpy(old_calls, at, (size_t)u->n_callees * w * sizeof(uint64_t));
                ONES(exit, 1);
                ONES(at, u->n_callees);
                ONES(in, body->block_count);
                memcpy(in, ROW(f->entry, i), w * sizeof(uint64_t));
                for (bool again = true; again;) {
                    again = false;
                    for (uint32_t b = 0; b < body->block_count; b++) {
                        memcpy(cur, in + (size_t)b * w, w * sizeof(uint64_t));
                        bool ends = false;
                        for (uint32_t e = u->first_event[b]; e < u->first_event[b + 1] && !ends; e++) {
                            GlobalEvent ev = u->events[e];
                            switch (ev.kind) {
                                case GEV_CALL: {
                                    int callee = u->callees[ev.arg];
                                    for (uint32_t k = 0; k < w; k++) {
                                        at[(size_t)ev.arg * w + k] &= cur[k];
                                        cur[k] = (cur[k] & ~ROW(f->may_null, callee)[k]) | ROW(f->exit, callee)[k];
                                    }
                                    break;
                                }
                                case GEV_OUTSIDE: for (uint32_t k = 0; k < w; k++) cur[k] &= ~f->outside[k]; break;
                                case GEV_THROUGH: for (uint32_t k = 0; k < w; k++) cur[k] &= ~f->escaped[k]; break;
                                case GEV_STORE: cur[ev.arg >> 6] &= ~((uint64_t)1 << (ev.arg & 63)); break;
                                case GEV_NORETURN: ends = true; break;
                            }
                        }
                        if (ends) continue;
                        const MirTerminator *end = &body->blocks[b].terminator;
                        MirBlockId succs[2];
                        int n_succs = 0;
                        if (end->kind == MIR_TERM_RETURN) {
                            for (uint32_t k = 0; k < w; k++) exit[k] &= cur[k];
                        } else if (end->kind == MIR_TERM_GOTO) {
                            succs[n_succs++] = end->goto_target;
                        } else if (end->kind == MIR_TERM_SWITCH_INT) {
                            succs[n_succs++] = end->switch_int.then_bb;
                            succs[n_succs++] = end->switch_int.else_bb;
                        }
                        for (int k2 = 0; k2 < n_succs; k2++) {
                            uint64_t *to = in + (size_t)succs[k2] * w;
                            for (uint32_t k = 0; k < w; k++) {
                                if (to[k] & ~cur[k]) {
                                    to[k] &= cur[k];
                                    again = again || succs[k2] <= b;
                                }
                            }
                        }
                    }
                }
                if (u->needs_dataflow) {   // Its dataflow knows better about what it tracks
                    const uint64_t *mine = ROW(tracked, i);
                    for (uint32_t k = 0; k < w; k++) {
                        exit[k] = (ROW(full_exit, i)[k] & mine[k]) | (exit[k] & ~mine[k]);
                        for (int c = 0; c < u->n_callees; c++) {
                            size_t x = (size_t)c * w + k;
                            at[x] = (full_calls[first_edge[i] * w + x] & mine[k]) | (at[x] & ~mine[k]);
                        }
                    }
                }
                if (memcmp(old, exit, w * sizeof(uint64_t)) != 0 ||
                    memcmp(old_calls, at, (size_t)u->n_callees * w * sizeof(uint64_t)) != 0) moved = true;
            }
            memcpy(old, f->entry, size * sizeof(uint64_t));
            for (int i = 0; i < n_bodies; i++) memset(ROW(f->entry, i), f->is_root[i] ? 0 : 0xff, w * sizeof(uint64_t));
            for (int i = 0; i < n_bodies; i++) {
                for (int c = 0; c < use[i].n_callees; c++) {
                    uint64_t *to = ROW(f->entry, use[i].callees[c]);
                    for (uint32_t k = 0; k < w; k++) to[k] &= calls[(first_edge[i] + (size_t)c) * w + k];
                }
            }
            if (memcmp(old, f->entry, size * sizeof(uint64_t)) != 0) moved = true;
        }

        // Then the dataflow of the bodies that set global pointers, if what it depends on changed
        bool ran = false;
        for (int o = 0; o < n_order; o++) {
            int i = order[o];
            const BodyGlobalUse *u = &use[i];
            if (!u->needs_dataflow) continue;
            const uint64_t *mine = ROW(tracked, i);
            bool stale = !has_run[i] || rows_differ(ROW(seen_entry, i), ROW(f->entry, i), mine, w) ||
                         (u->calls_outside && rows_differ(ROW(seen_outside, i), f->outside, mine, w));
            for (int c = 0; c < u->n_callees && !stale; c++) {
                size_t x = (first_edge[i] + (size_t)c) * w;
                stale = rows_differ(seen_may_null + x, ROW(f->may_null, u->callees[c]), mine, w) ||
                        rows_differ(seen_exit + x, ROW(f->exit, u->callees[c]), mine, w);
            }
            if (!stale) continue;
            memcpy(ROW(seen_entry, i), ROW(f->entry, i), w * sizeof(uint64_t));
            memcpy(ROW(seen_outside, i), f->outside, w * sizeof(uint64_t));
            for (int c = 0; c < u->n_callees; c++) {
                size_t x = (first_edge[i] + (size_t)c) * w;
                memcpy(seen_may_null + x, ROW(f->may_null, u->callees[c]), w * sizeof(uint64_t));
                memcpy(seen_exit + x, ROW(f->exit, u->callees[c]), w * sizeof(uint64_t));
            }
            has_run[i] = true;
            ran = true;
            for (int c = 0; c < u->n_callees; c++) ONES(ROW(one.entry, u->callees[c]), 1);
            memcpy(ROW(stores, i), ROW(static_stores, i), w * sizeof(uint64_t));
            ONES(ROW(full_exit, i), 1);
            one.stores = ROW(stores, i);
            one.exit = ROW(full_exit, i);
            mir_check_body(mir, mir->bodies[i], diag, never_null, NULL, f, i, &one, NULL);
            for (int c = 0; c < u->n_callees; c++) {
                memcpy(full_calls + (first_edge[i] + (size_t)c) * w, ROW(one.entry, u->callees[c]), w * sizeof(uint64_t));
            }
            // What it leaves set, for its callers that run after it
            uint64_t *exit = ROW(f->exit, i);
            for (uint32_t k = 0; k < w; k++) exit[k] = (ROW(full_exit, i)[k] & mine[k]) | (exit[k] & ~mine[k]);
        }
        settled = !ran;
    }
    #undef ROW
    #undef ONES
    if (!settled) {   // Then know nothing, as without these facts
        memset(f->entry, 0, size * sizeof(uint64_t));
        memset(f->exit, 0, size * sizeof(uint64_t));
        memset(f->may_null, 0xff, size * sizeof(uint64_t));
        memset(f->outside, 0xff, w * sizeof(uint64_t));
        memset(f->escaped, 0xff, w * sizeof(uint64_t));
    }
    free(first_edge);
    free(calls);
    free(full_exit);
    free(full_calls);
    free(static_stores);
    free(one.entry);
    free(old);
    free(seen_entry);
    free(seen_outside);
    free(seen_may_null);
    free(seen_exit);
    free(has_run);
    free(in);
    free(cur);
    free(old_calls);
    free(order);
    free(stores);
    free(from_outside);
    free(tracked);
    for (int i = 0; i < n_bodies; i++) {
        free(use[i].callees);
        free(use[i].events);
        free(use[i].first_event);
    }
    free(use);
    return true;
}

static void free_global_facts(GlobalFacts *f) {
    free(f->symbol);
    free(f->offset);
    free(f->escaped);
    free(f->outside);
    free(f->entry);
    free(f->may_null);
    free(f->exit);
    free(f->names);
    free(f->name_body);
    free(f->quiet);
    free(f->is_root);
}

// Works out which allocators (see find_allocators) never return null, as `xmalloc` does when
// it stops the program if `malloc` fails. Returns whether any does.
static void free_never_null(NeverNull *never_null) {
    free(never_null->first);
    free(never_null->offset);
    free(never_null->is_set);
}

// The flow of `body`, of the file whose functions `flows` shows, or NULL for a prototype
static ResultFlow *body_flow(const ResultFlows *flows, const MirBody *body) {
    for (int k = 0; k < flows->count; k++) {
        if (flows->items[k].body == body) return &flows->items[k];
    }
    return NULL;
}

// Finds the allocators, in all the files, that never return null
static void find_allocator_nulls(MirModule *const *mods, int mod_count, DiagEngine *diag) {
    // An allocator may return another's result: what is known of callees helps their callers
    for (bool changed = true; changed;) {
        changed = false;
        for (int m = 0; m < mod_count; m++) {
            const MirModule *mir = mods[m];
            bool any = false;
            for (int i = 0; i < mir->body_count && !any; i++) {
                const ResultFlow *flow = body_flow(mir->flows, mir->bodies[i]);
                any = flow && flow->allocates && !flow->nonnull;
            }
            if (!any) continue;
            // The global pointers never null so far: allocators found may add to them
            NeverNull never_null = find_never_null(mir, diag);
            for (int i = 0; i < mir->body_count; i++) {
                ResultFlow *flow = body_flow(mir->flows, mir->bodies[i]);
                if (!flow || !flow->allocates || flow->nonnull) continue;
                bool nonnull = false;
                mir_check_body(mir, mir->bodies[i], diag, &never_null, NULL, NULL, i, NULL, &nonnull);
                if (nonnull) flow->nonnull = changed = true;
            }
            free_never_null(&never_null);
        }
    }
}

void mir_check_safety(MirModule *const *mods, int mod_count, DiagEngine *diag) {
    find_allocator_nulls(mods, mod_count, diag);
    NameUses *name_uses = mod_count > 1 ? find_name_uses(mods, mod_count) : NULL;
    for (int m = 0; m < mod_count; m++) {
        const MirModule *mir = mods[m];
        NeverNull never_null = find_never_null(mir, diag);
        GlobalFacts facts;
        bool has_facts = find_global_facts(mir, diag, &never_null, name_uses, m, &facts);
        for (int i = 0; i < mir->body_count; i++) {
            const MirBody *body = mir->bodies[i];
            if (body->is_noreturn && body->block_count > 0 && body->blocks[0].terminator.kind != MIR_TERM_NONE &&
                can_return(body)) {
                char msg[200];
                snprintf(msg, sizeof(msg), "`%s` is declared `noreturn`, but it may return", body->name);
                diag_emit(diag, DIAG_ERROR, body->span, msg, "null checks that call it rely on this");
            }
            mir_check_body(mir, body, diag, &never_null, NULL, has_facts ? &facts : NULL, i, NULL, NULL);
        }
        if (has_facts) free_global_facts(&facts);
        free_never_null(&never_null);
    }
    if (name_uses) free_name_uses(name_uses);
}

// ============================================================================
// 5. MIR CFG PRETTY-PRINTER
// ============================================================================

static void mir_print_place(const MirBody *body, MirPlace p) {
    if (p.deref) printf("(*");
    printf("_%u(%s)", p.local, body->locals[p.local].name);
    if (p.deref) printf(")");
    if (p.field) printf(".%s", p.field->name);
}

static void mir_print_operand(const MirBody *body, MirOperand op) {
    switch (op.kind) {
        case MIR_OP_COPY:        mir_print_place(body, op.place); break;
        case MIR_OP_CONST_INT:   printf("%lld", op.int_val); break;
        case MIR_OP_CONST_FLOAT:
            if (op.type && op.type->kind == HIR_TY_LONG_DOUBLE) printf("%Lg", ld_value(op.ld_val));
            else printf("%g", op.float_val);
            break;
        case MIR_OP_CONST_STR:   printf("\"%s\"", op.str_val); break;
    }
}

void mir_print(const MirModule *mir) {
    for (int i = 0; i < mir->body_count; i++) {
        const MirBody *body = mir->bodies[i];
        printf("fn %s() {\n", body->name);
        for (uint32_t b = 0; b < body->block_count; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            printf("  bb%u:\n", bb->id);
            for (int s = 0; s < bb->stmt_count; s++) {
                MirStmt st = bb->stmts[s];
                if (st.kind == MIR_STMT_STORAGE_DEAD) {
                    printf("    StorageDead(_%u);\n", st.dead_local);
                    continue;
                }
                printf("    ");
                mir_print_place(body, st.assign.lhs);
                printf(" = ");
                MirRvalue rv = st.assign.rhs;
                switch (rv.kind) {
                    case MIR_RV_USE:
                        mir_print_operand(body, rv.use);
                        break;
                    case MIR_RV_REF:
                        printf("&");
                        mir_print_place(body, rv.ref_place);
                        break;
                    case MIR_RV_CAST:
                        printf("cast(");
                        mir_print_operand(body, rv.cast_from);
                        printf(")");
                        break;
                    case MIR_RV_GLOBAL_ADDR:
                        printf("&global %s", rv.global_name);
                        break;
                    case MIR_RV_ZERO:
                        printf("zero");
                        break;
                    case MIR_RV_FUNC_ADDR:
                        printf("&fn %s", rv.global_name);
                        break;
                    case MIR_RV_VA_START:
                    case MIR_RV_VA_ARG:
                        printf("%s(", rv.kind == MIR_RV_VA_START ? "va_start" : "va_arg");
                        mir_print_operand(body, rv.va_ap);
                        printf(")");
                        break;
                    case MIR_RV_UNARY:
                        printf("%s", rv.unary.op == TOKEN_MINUS ? "-" :
                                     rv.unary.op == TOKEN_TILDE ? "~" : "!");
                        mir_print_operand(body, rv.unary.operand);
                        break;
                    case MIR_RV_BINARY:
                        mir_print_operand(body, rv.binary.lhs);
                        printf(" %.*s ", st.span.length, st.span.start);
                        mir_print_operand(body, rv.binary.rhs);
                        break;
                    case MIR_RV_CALL:
                        if (rv.call.is_indirect) printf("(*_%u)(", rv.call.callee);
                        else printf("%s(", rv.call.func_name);
                        for (int a = 0; a < rv.call.arg_count; a++) {
                            if (a > 0) printf(", ");
                            mir_print_operand(body, rv.call.args[a]);
                        }
                        printf(")");
                        break;
                }
                printf(";\n");
            }

            printf("    ");
            switch (bb->terminator.kind) {
                case MIR_TERM_NONE:
                    printf("<unterminated>\n");
                    break;
                case MIR_TERM_GOTO:
                    printf("goto -> bb%u;\n", bb->terminator.goto_target);
                    break;
                case MIR_TERM_SWITCH_INT:
                    printf("switchInt(");
                    mir_print_operand(body, bb->terminator.switch_int.cond);
                    printf(") -> [otherwise: bb%u, 0: bb%u];\n",
                           bb->terminator.switch_int.then_bb,
                           bb->terminator.switch_int.else_bb);
                    break;
                case MIR_TERM_RETURN:
                    printf("return");
                    if (bb->terminator.has_return_val) {
                        printf(" ");
                        mir_print_operand(body, bb->terminator.return_val);
                    }
                    printf(";\n");
                    break;
            }
            printf("\n");
        }
        printf("}\n\n");
    }
}

// ============================================================================
// 6. DROP ELABORATION (Rust-Style Automatic `free()` Insertion in MIR)
// ============================================================================

typedef enum {
    OWN_BOTTOM = 0,   // Unreachable path (dataflow identity)
    OWN_NONE,         // Non-owning value (int, stack borrow, parameter, never assigned)
    OWN_LIVE,         // Owns a live heap allocation from malloc()
    OWN_MOVED,        // Ownership transferred to another variable, callee, or return
    OWN_FREED,        // Explicitly freed via free()
    OWN_ESCAPED,      // Its address was taken: code we cannot see may free it, so never drop
    OWN_MAYBE         // Live on some paths, moved/freed on others (needs drop flag!)
} OwnershipState;

static OwnershipState join_ownership(OwnershipState a, OwnershipState b) {
    if (a == OWN_BOTTOM) return b;
    if (b == OWN_BOTTOM) return a;
    if (a == b) return a;
    if (a == OWN_ESCAPED || b == OWN_ESCAPED) return OWN_ESCAPED;
    if (a == OWN_LIVE || b == OWN_LIVE || a == OWN_MAYBE || b == OWN_MAYBE) return OWN_MAYBE;
    return OWN_NONE;  // Mixed non-owning states: nothing to drop either way
}

static bool own_is_owning(OwnershipState s) {
    return s == OWN_LIVE || s == OWN_MAYBE;
}

// A call that returns new memory, which the caller owns: `malloc`, `calloc`, or an allocator
// of the file (see find_allocators)
static bool is_malloc_call(MirRvalue rhs) {
    return rhs.kind == MIR_RV_CALL && !rhs.call.is_indirect &&
           (rhs.call.allocates || strcmp(rhs.call.func_name, "malloc") == 0 ||
            strcmp(rhs.call.func_name, "calloc") == 0);
}

static bool is_free_call(MirRvalue rhs) {
    return rhs.kind == MIR_RV_CALL && strcmp(rhs.call.func_name, "free") == 0;
}

// Ownership transfer function. With a builder, it also emits the drop-flag updates
// that keep each flagged slot's runtime flag equal to "this slot owns a live allocation".
typedef struct {
    const MirBody *body;
    const SlotTable *t;
    MirBuilder *b;           // NULL: update states only
    MirLocalId *flags;       // Drop flag local per slot (UINT32_MAX = none)
    MirBuilder *flag_alloc;  // Set while allocating flags: gives one to every slot copied
                             // while it may own, so its new owner learns whether it does
    HirType *int_ty;
    Span span;
} DropCtx;

static void emit_flag_assign(DropCtx *dc, uint32_t s, MirOperand value) {
    if (!dc->b || dc->flags[s] == UINT32_MAX) return;
    mir_push_stmt(dc->b, (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = dc->span,
        .assign = {
            .lhs = { .local = dc->flags[s] },
            .rhs = { .kind = MIR_RV_USE, .use = value }
        }
    });
}

static void own_set(DropCtx *dc, OwnershipState *own, uint32_t s, OwnershipState v) {
    own[s] = v;
    emit_flag_assign(dc, s, (MirOperand){
        .kind = MIR_OP_CONST_INT, .type = dc->int_ty, .int_val = v == OWN_LIVE
    });
}

// `dst = src`: dst takes over whatever src owned
static void own_transfer(DropCtx *dc, OwnershipState *own, uint32_t dst, uint32_t src) {
    if (src == dst) return;
    if (!own_is_owning(own[src])) {
        own_set(dc, own, dst, OWN_NONE);
        return;
    }
    if (dc->flag_alloc && own[src] == OWN_MAYBE && dc->flags[src] == UINT32_MAX) {
        dc->flags[src] = mir_new_temp(dc->flag_alloc, dc->int_ty, dc->span);
    }
    own[dst] = own[src];
    if (own[src] == OWN_MAYBE && dc->flags[src] != UINT32_MAX) {
        emit_flag_assign(dc, dst, (MirOperand){
            .kind = MIR_OP_COPY, .type = dc->int_ty, .place = { .local = dc->flags[src] }
        });
    } else {
        emit_flag_assign(dc, dst, (MirOperand){
            .kind = MIR_OP_CONST_INT, .type = dc->int_ty, .int_val = own[src] == OWN_LIVE
        });
    }
    own_set(dc, own, src, OWN_MOVED);
}

static void own_move_out(DropCtx *dc, OwnershipState *own, uint32_t s) {
    if (s != NO_SLOT && own_is_owning(own[s])) own_set(dc, own, s, OWN_MOVED);
}

static void own_move_operand(DropCtx *dc, OwnershipState *own, MirOperand op) {
    if (op.kind != MIR_OP_COPY) return;
    own_move_out(dc, own, slot_of_place(dc->t, op.place));
    uint32_t lo, hi;
    if (place_field_slots(dc->t, op.place, op.type, &lo, &hi)) {
        for (uint32_t f = lo; f < hi; f++) own_move_out(dc, own, f);
    }
}

static void drop_transfer_stmt(DropCtx *dc, OwnershipState *own, MirStmt stmt) {
    const SlotTable *t = dc->t;
    if (stmt.kind == MIR_STMT_STORAGE_DEAD && stmt.dead_local < t->n_locals) {
        // Dropped already: the next time its scope is entered, it owns nothing
        MirLocalId dead = stmt.dead_local;
        dc->span = stmt.span;
        for (uint32_t i = 0; i <= t->count[dead]; i++) {
            own_set(dc, own, i == 0 ? dead : t->first[dead] + i - 1, OWN_NONE);
        }
    }
    if (stmt.kind != MIR_STMT_ASSIGN) return;

    MirPlace lhs = stmt.assign.lhs;
    MirRvalue rhs = stmt.assign.rhs;
    dc->span = stmt.span;

    // 1. Manual `free(ptr)` marks ptr as OWN_FREED
    if (is_free_call(rhs) && rhs.call.arg_count >= 1 && rhs.call.args[0].kind == MIR_OP_COPY) {
        uint32_t s = slot_of_place(t, rhs.call.args[0].place);
        if (s != NO_SLOT && own_is_owning(own[s])) own_set(dc, own, s, OWN_FREED);
    }

    // 2. Passing an owned heap pointer (or a struct holding some) to a function moves it
    if (rhs.kind == MIR_RV_CALL && !is_free_call(rhs)) {
        for (int i = 0; i < rhs.call.arg_count; i++) {
            if (arg_takes_ownership(&rhs, i)) own_move_operand(dc, own, rhs.call.args[i]);
        }
    }

    for (int i = 0; i < stmt.given_up_count; i++) own_move_out(dc, own, stmt.given_up[i]);
    for (int i = 0; i < stmt.numbered_count; i++) own_move_out(dc, own, stmt.numbered[i]);

    // 3. `&x` escapes every pointer stored in `x`
    if (rhs.kind == MIR_RV_REF && !rhs.ref_place.deref) {
        uint32_t s = slot_of_place(t, rhs.ref_place);
        if (s != NO_SLOT) own_set(dc, own, s, OWN_ESCAPED);
        uint32_t lo, hi;
        if (place_field_slots(t, rhs.ref_place, mir_place_type(dc->body, rhs.ref_place), &lo, &hi)) {
            for (uint32_t f = lo; f < hi; f++) own_set(dc, own, f, OWN_ESCAPED);
        }
    }

    // 4. Whole-struct assignment moves each pointer field into the matching destination field
    uint32_t dlo, dhi, slo, shi;
    if (place_field_slots(t, lhs, mir_place_type(dc->body, lhs), &dlo, &dhi)) {
        if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
            place_field_slots(t, rhs.use.place, rhs.use.type, &slo, &shi) &&
            shi - slo == dhi - dlo) {
            if (slo != dlo) {
                for (uint32_t i = 0; i < dhi - dlo; i++) own_transfer(dc, own, dlo + i, slo + i);
            }
        } else {
            if (rhs.kind == MIR_RV_USE) own_move_operand(dc, own, rhs.use);
            for (uint32_t i = dlo; i < dhi; i++) own_set(dc, own, i, OWN_NONE);
        }
        return;
    }

    // 5. Assignment to a pointer local or pointer field (`dst = ...`)
    uint32_t dst = slot_of_place(t, lhs);
    if (dst == NO_SLOT) {
        // Storing through `*p` / `p->f` hands ownership to memory we do not track, but for
        // `p->next = p`, which does not outlive itself
        bool into_itself = lhs.deref && rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
                           slot_of_place(t, rhs.use.place) == slot_of_place(t, (MirPlace){ .local = lhs.local });
        if (rhs.kind == MIR_RV_USE && !into_itself) own_move_operand(dc, own, rhs.use);
        return;
    }
    if (is_malloc_call(rhs)) {
        own_set(dc, own, dst, OWN_LIVE);
    } else if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
               slot_of_place(t, rhs.use.place) != NO_SLOT &&
               !(dst < t->n_locals && dc->body->locals[dst].is_borrow)) {
        own_transfer(dc, own, dst, slot_of_place(t, rhs.use.place));
    } else {
        own_set(dc, own, dst, OWN_NONE);
    }
}

// `free(place)` as a MIR statement
static MirStmt make_free_call_stmt(MirBuilder *b, MirPlace target, HirType *target_ty, Span span) {
    HirType *void_ty = ARENA_NEW(b->arena, HirType);
    void_ty->kind = HIR_TY_VOID;

    MirLocalId tmp = mir_new_temp(b, void_ty, span);
    MirOperand *args = ARENA_ARRAY(b->arena, MirOperand, 1);
    args[0] = (MirOperand){ .kind = MIR_OP_COPY, .type = target_ty, .place = target };

    return (MirStmt){
        .kind = MIR_STMT_ASSIGN,
        .span = span,
        .assign = {
            .lhs = { .local = tmp },
            .rhs = {
                .kind = MIR_RV_CALL,
                .call = {
                    .func_name = intern_cstr(b->interner, "free"),
                    .args = args,
                    .arg_count = 1,
                    .fixed_arg_count = 1
                }
            }
        }
    };
}

// Drop slot `s` at scope exit: `free()` if it owns, `if (flag) free()` if it may own
static void emit_slot_drop(MirBuilder *b, const SlotTable *t, const MirLocalId *flags,
                           const OwnershipState *own, MirLocalId owner, uint32_t s,
                           HirType *int_ty, Span span) {
    if (own[s] != OWN_LIVE && !(own[s] == OWN_MAYBE && flags[s] != UINT32_MAX)) return;
    MirPlace place = { .local = owner };
    HirType *ty = b->body->locals[owner].type;
    if (s >= t->n_locals) {
        HirField *field = ARENA_NEW(b->arena, HirField);
        *field = t->field[s];
        place.field = field;
        ty = field->type;
    }

    if (own[s] == OWN_LIVE) {
        mir_push_stmt(b, make_free_call_stmt(b, place, ty, span));
    } else if (own[s] == OWN_MAYBE && flags[s] != UINT32_MAX) {
        MirBlockId drop_bb = mir_new_block(b);
        MirBlockId cont_bb = mir_new_block(b);
        mir_terminate(b, (MirTerminator){
            .kind = MIR_TERM_SWITCH_INT,
            .span = span,
            .switch_int = {
                .cond = { .kind = MIR_OP_COPY, .type = int_ty, .place = { .local = flags[s] } },
                .then_bb = drop_bb,
                .else_bb = cont_bb
            }
        });
        b->current_bb = drop_bb;
        mir_push_stmt(b, make_free_call_stmt(b, place, ty, span));
        mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = span, .goto_target = cont_bb });
        b->current_bb = cont_bb;
    }
}

static void elaborate_drops_body(MirBody *body, Arena *arena, StringInterner *interner) {
    uint32_t orig_blocks = body->block_count;
    if (orig_blocks == 0 || body->local_count == 0) return;

    SlotTable table = slot_table_build(body);
    const SlotTable *t = &table;
    uint32_t n_slots = table.n_slots;

    // Per block, `n_slots` states each
    OwnershipState *in_own = xcalloc((size_t)orig_blocks * n_slots, sizeof(OwnershipState));
    OwnershipState *out_own = xcalloc((size_t)orig_blocks * n_slots, sizeof(OwnershipState));
    OwnershipState *cur = xmalloc(n_slots * sizeof(OwnershipState));
    size_t row = n_slots * sizeof(OwnershipState);
    #define OWN_ROW(states, b) ((states) + (size_t)(b) * n_slots)
    MirLocalId *drop_flags = xmalloc(sizeof(MirLocalId) * n_slots);
    for (uint32_t s = 0; s < n_slots; s++) {
        drop_flags[s] = UINT32_MAX;
        in_own[s] = OWN_NONE;
    }

    HirType *int_ty = ARENA_NEW(arena, HirType);
    int_ty->kind = HIR_TY_INT;
    int_ty->size = 4;
    int_ty->align = 4;

    // `dc.flags` owns the flags from here on
    DropCtx dc = { .body = body, .t = t, .b = NULL, .flags = drop_flags, .int_ty = int_ty };

    // Step 1: Forward dataflow to compute ownership state at every basic block
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t b = 0; b < orig_blocks; b++) {
            if (OWN_ROW(in_own, b)[0] == OWN_BOTTOM) continue;  // Not (yet) reachable
            memcpy(cur, OWN_ROW(in_own, b), row);

            const MirBasicBlock *bb = &body->blocks[b];
            for (int s = 0; s < bb->stmt_count; s++) {
                drop_transfer_stmt(&dc, cur, bb->stmts[s]);
            }

            if (memcmp(cur, OWN_ROW(out_own, b), row) != 0) {
                memcpy(OWN_ROW(out_own, b), cur, row);
                changed = true;
            }

            MirBlockId succs[2];
            int sc = 0;
            if (bb->terminator.kind == MIR_TERM_GOTO) {
                succs[sc++] = bb->terminator.goto_target;
            } else if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
                succs[sc++] = bb->terminator.switch_int.then_bb;
                succs[sc++] = bb->terminator.switch_int.else_bb;
            }

            for (int k = 0; k < sc; k++) {
                MirBlockId dst = succs[k];
                for (uint32_t s = 0; s < n_slots; s++) {
                    OwnershipState joined = join_ownership(OWN_ROW(in_own, dst)[s], OWN_ROW(out_own, b)[s]);
                    if (joined != OWN_ROW(in_own, dst)[s]) {
                        OWN_ROW(in_own, dst)[s] = joined;
                        changed = true;
                    }
                }
            }
        }
    }

    MirBuilder builder = {
        .arena = arena,
        .interner = interner,
        .body = body,
        .current_bb = 0
    };

    // Step 2: Allocate a drop flag for every slot that may own an allocation at its
    // StorageDead, or when it is copied to another slot
    dc.flag_alloc = &builder;
    for (uint32_t b = 0; b < orig_blocks; b++) {
        if (OWN_ROW(in_own, b)[0] == OWN_BOTTOM) continue;
        memcpy(cur, OWN_ROW(in_own, b), row);
        const MirBasicBlock *bb = &body->blocks[b];
        for (int s = 0; s < bb->stmt_count; s++) {
            MirStmt st = bb->stmts[s];
            if (st.kind == MIR_STMT_STORAGE_DEAD && st.dead_local < t->n_locals) {
                MirLocalId dead = st.dead_local;
                for (uint32_t i = 0; i <= t->count[dead]; i++) {
                    uint32_t slot = i == 0 ? dead : t->first[dead] + i - 1;
                    if (cur[slot] == OWN_MAYBE && dc.flags[slot] == UINT32_MAX) {
                        dc.flags[slot] = mir_new_temp(&builder, int_ty, st.span);
                    }
                }
            }
            drop_transfer_stmt(&dc, cur, st);
        }
    }

    dc.flag_alloc = NULL;

    // Step 3: Rewrite each original block to maintain drop flags & inject free()
    for (uint32_t b = 0; b < orig_blocks; b++) {
        memcpy(cur, OWN_ROW(in_own, b), row);

        MirBasicBlock *bb = &body->blocks[b];
        MirStmt *old_stmts = bb->stmts;
        int old_count = bb->stmt_count;
        MirTerminator old_term = bb->terminator;

        // Allocate a fresh statement array so pushing new statements never overwrites old_stmts!
        bb->stmt_cap = old_count + 16;
        bb->stmts = ARENA_ARRAY(arena, MirStmt, (size_t)bb->stmt_cap);
        bb->stmt_count = 0;
        bb->terminator.kind = MIR_TERM_NONE;
        builder.current_bb = b;

        // Initialize drop flags to 0 in entry block bb0
        if (b == 0) {
            for (uint32_t s = 0; s < n_slots; s++) {
                if (dc.flags[s] != UINT32_MAX) {
                    dc.b = &builder;
                    dc.span = body->span;
                    emit_flag_assign(&dc, s, (MirOperand){
                        .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0
                    });
                }
            }
            dc.b = NULL;
        }

        bool reachable = OWN_ROW(in_own, b)[0] != OWN_BOTTOM;
        for (int s = 0; s < old_count; s++) {
            MirStmt st = old_stmts[s];

            if (st.kind == MIR_STMT_ASSIGN) {
                if (reachable) {
                    dc.b = &builder;  // Emits the flag updates for this statement first
                    drop_transfer_stmt(&dc, cur, st);
                    dc.b = NULL;
                }
                mir_push_stmt(&builder, st);
            } else if (st.kind == MIR_STMT_STORAGE_DEAD) {
                MirLocalId dead = st.dead_local;
                if (reachable && dead < t->n_locals) {
                    // Rust-style Drop: the pointer fields, then the local itself
                    for (uint32_t i = 0; i < t->count[dead]; i++) {
                        emit_slot_drop(&builder, t, dc.flags, cur, dead, t->first[dead] + i, int_ty, st.span);
                    }
                    emit_slot_drop(&builder, t, dc.flags, cur, dead, dead, int_ty, st.span);
                    dc.b = &builder;
                    drop_transfer_stmt(&dc, cur, st);
                    dc.b = NULL;
                }
                mir_push_stmt(&builder, st);
            }
        }

        mir_terminate(&builder, old_term);
    }

    #undef OWN_ROW
    free(in_own);
    free(out_own);
    free(cur);
    free(dc.flags);
    slot_table_free(&table);
}

void mir_elaborate_drops(MirModule *mir, Arena *mir_arena, StringInterner *interner) {
    for (int i = 0; i < mir->body_count; i++) {
        elaborate_drops_body(mir->bodies[i], mir_arena, interner);
    }
}
