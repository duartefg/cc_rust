#include "mir.h"
#include <limits.h>
#include <stdlib.h>

// Simplifies the MIR after the safety checks, for faster code. What a program does stays
// the same.

// ----------------------------------------------------------------------------
// Uses of locals
// ----------------------------------------------------------------------------

static void visit_place(MirPlace place, MirVisitor visit, void *ctx) {
    visit(ctx, place.local, place.deref ? MIR_USE_POINTER : MIR_USE_READ);
}

void mir_visit_operand(const MirOperand *op, MirVisitor visit, void *ctx) {
    if (op->kind == MIR_OP_COPY) visit_place(op->place, visit, ctx);
}

void mir_visit_stmt(const MirStmt *st, MirVisitor visit, void *ctx) {
    if (st->kind != MIR_STMT_ASSIGN) return;
    const MirRvalue *rhs = &st->assign.rhs;
    MirPlace lhs = st->assign.lhs;
    switch (rhs->kind) {
        case MIR_RV_USE:      mir_visit_operand(&rhs->use, visit, ctx); break;
        case MIR_RV_CAST:     mir_visit_operand(&rhs->cast_from, visit, ctx); break;
        case MIR_RV_UNARY:    mir_visit_operand(&rhs->unary.operand, visit, ctx); break;
        case MIR_RV_VA_START:
        case MIR_RV_VA_ARG:   mir_visit_operand(&rhs->va_ap, visit, ctx); break;
        case MIR_RV_REF:
            visit(ctx, rhs->ref_place.local, rhs->ref_place.deref ? MIR_USE_POINTER : MIR_USE_MEMORY);
            break;
        case MIR_RV_BINARY:
            mir_visit_operand(&rhs->binary.lhs, visit, ctx);
            mir_visit_operand(&rhs->binary.rhs, visit, ctx);
            break;
        case MIR_RV_CALL:
            for (int i = 0; i < rhs->call.arg_count; i++) mir_visit_operand(&rhs->call.args[i], visit, ctx);
            if (rhs->call.is_indirect) visit(ctx, rhs->call.callee, MIR_USE_READ);
            break;
        case MIR_RV_GLOBAL_ADDR:
        case MIR_RV_FUNC_ADDR:
        case MIR_RV_ZERO:
            break;
    }
    if (lhs.deref) visit(ctx, lhs.local, MIR_USE_POINTER_TO_STORE);
    else visit(ctx, lhs.local, lhs.field || rhs->kind == MIR_RV_ZERO ? MIR_USE_MEMORY : MIR_USE_SET);
}

void mir_visit_terminator(const MirTerminator *term, MirVisitor visit, void *ctx) {
    if (term->kind == MIR_TERM_SWITCH_INT) mir_visit_operand(&term->switch_int.cond, visit, ctx);
    if (term->kind == MIR_TERM_RETURN && term->has_return_val) mir_visit_operand(&term->return_val, visit, ctx);
}

// ----------------------------------------------------------------------------
// Constant folding
// ----------------------------------------------------------------------------

typedef struct {
    int sets;          // How many statements set it
    int uses;
    bool in_memory;    // Its address is taken, or it is set in parts
    bool is_const;     // Always `val`
    long long val;
} LocalInfo;

static bool is_pointer_type(const HirType *t) { return t && t->kind == HIR_TY_POINTER; }

// `v` as a value of type `t` is kept in a register: extended from its low bytes
static long long extend(const HirType *t, long long v) {
    if (!hir_is_integer(t)) return v;
    switch (t->size) {
        case 1:  return t->is_unsigned ? (long long)(uint8_t)v : (long long)(int8_t)v;
        case 2:  return t->is_unsigned ? (long long)(uint16_t)v : (long long)(int16_t)v;
        case 4:  return t->is_unsigned ? (long long)(uint32_t)v : (long long)(int32_t)v;
        default: return v;
    }
}

static bool is_const_int(const MirOperand *op) {
    return op->kind == MIR_OP_CONST_INT && (hir_is_integer(op->type) || is_pointer_type(op->type));
}

static bool fold_unary(TokenType op, long long a, long long *out) {
    switch (op) {
        case TOKEN_MINUS: *out = (long long)(0 - (unsigned long long)a); return true;
        case TOKEN_TILDE: *out = ~a; return true;
        case TOKEN_BANG:  *out = a == 0; return true;
        default:          return false;
    }
}

// As the generated code calculates it, in 64 bits. `false` leaves it to the program, which
// may never get there: a division by zero, say.
static bool fold_binary(TokenType op, bool is_unsigned, long long a, long long b, long long *out) {
    unsigned long long ua = (unsigned long long)a, ub = (unsigned long long)b;
    int by = (int)(ub & 63);
    switch (op) {
        case TOKEN_PLUS:      *out = (long long)(ua + ub); return true;
        case TOKEN_MINUS:     *out = (long long)(ua - ub); return true;
        case TOKEN_STAR:      *out = (long long)(ua * ub); return true;
        case TOKEN_AMPERSAND: *out = a & b; return true;
        case TOKEN_PIPE:      *out = a | b; return true;
        case TOKEN_CARET:     *out = a ^ b; return true;
        case TOKEN_LSHIFT:    *out = (long long)(ua << by); return true;
        case TOKEN_RSHIFT:
            if (is_unsigned) *out = (long long)(ua >> by);
            else             *out = a < 0 ? (long long)~(~ua >> by) : (long long)(ua >> by);
            return true;
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
            if (b == 0 || (!is_unsigned && a == LLONG_MIN && b == -1)) return false;
            if (op == TOKEN_SLASH) *out = is_unsigned ? (long long)(ua / ub) : a / b;
            else                   *out = is_unsigned ? (long long)(ua % ub) : a % b;
            return true;
        case TOKEN_EQUAL_EQUAL: *out = a == b; return true;
        case TOKEN_BANG_EQUAL:  *out = a != b; return true;
        case TOKEN_LT:          *out = is_unsigned ? ua < ub : a < b; return true;
        case TOKEN_LT_EQUAL:    *out = is_unsigned ? ua <= ub : a <= b; return true;
        case TOKEN_GT:          *out = is_unsigned ? ua > ub : a > b; return true;
        case TOKEN_GT_EQUAL:    *out = is_unsigned ? ua >= ub : a >= b; return true;
        case TOKEN_AMP_AMP:     *out = a && b; return true;
        case TOKEN_PIPE_PIPE:   *out = a || b; return true;
        default:                return false;
    }
}

// Whether `rhs`, stored in a `to`, is a known integer
static bool fold_rvalue(const MirRvalue *rhs, const HirType *to, long long *out) {
    if (!hir_is_integer(to) && !is_pointer_type(to)) return false;
    bool is_known = false;
    if (rhs->kind == MIR_RV_USE && is_const_int(&rhs->use)) {
        *out = rhs->use.int_val;
        is_known = true;
    } else if (rhs->kind == MIR_RV_CAST && is_const_int(&rhs->cast_from)) {
        *out = rhs->cast_from.int_val;
        if (to->kind == HIR_TY_BOOL) *out = *out != 0;
        is_known = true;
    } else if (rhs->kind == MIR_RV_UNARY && is_const_int(&rhs->unary.operand)) {
        is_known = fold_unary(rhs->unary.op, rhs->unary.operand.int_val, out);
    } else if (rhs->kind == MIR_RV_BINARY && is_const_int(&rhs->binary.lhs) && is_const_int(&rhs->binary.rhs)) {
        const HirType *t = rhs->binary.lhs.type;
        bool is_scaled = is_pointer_type(t) && (rhs->binary.op == TOKEN_PLUS || rhs->binary.op == TOKEN_MINUS);
        is_known = !is_scaled && fold_binary(rhs->binary.op, t->is_unsigned || is_pointer_type(t),
                                             rhs->binary.lhs.int_val, rhs->binary.rhs.int_val, out);
    }
    if (is_known) *out = extend(to, *out);
    return is_known;
}

static void count_use(void *ctx, MirLocalId local, MirUseKind kind) {
    LocalInfo *info = (LocalInfo *)ctx + local;
    if (kind == MIR_USE_SET) info->sets++;
    else info->uses++;
    if (kind == MIR_USE_MEMORY) info->in_memory = true;
}

static void count_uses(const MirBody *body, LocalInfo *info) {
    for (uint32_t i = 0; i < body->local_count; i++) info[i].sets = info[i].uses = 0;
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) mir_visit_stmt(&bb->stmts[i], count_use, info);
        mir_visit_terminator(&bb->terminator, count_use, info);
    }
}

// Puts the constant in place of a local that always holds it
static void replace_operand(const LocalInfo *info, MirOperand *op) {
    if (op->kind != MIR_OP_COPY || op->place.deref || op->place.field || !info[op->place.local].is_const) return;
    long long val = extend(op->type, info[op->place.local].val);
    op->kind = MIR_OP_CONST_INT;
    op->int_val = val;
}

static void replace_operands(const LocalInfo *info, MirStmt *st) {
    MirRvalue *rhs = &st->assign.rhs;
    switch (rhs->kind) {
        case MIR_RV_USE:   replace_operand(info, &rhs->use); break;
        case MIR_RV_CAST:  replace_operand(info, &rhs->cast_from); break;
        case MIR_RV_UNARY: replace_operand(info, &rhs->unary.operand); break;
        case MIR_RV_BINARY:
            replace_operand(info, &rhs->binary.lhs);
            replace_operand(info, &rhs->binary.rhs);
            break;
        case MIR_RV_CALL:
            for (int i = 0; i < rhs->call.arg_count; i++) replace_operand(info, &rhs->call.args[i]);
            break;
        default: break;
    }
}

// Whether reading `op` may be left out. The memory behind a pointer may be `volatile`.
static bool is_pure_operand(const MirBody *body, const MirOperand *op) {
    return op->kind != MIR_OP_COPY || (!op->place.deref && !body->has_volatile);
}

// Whether leaving `rhs` out changes nothing but the value it gives
static bool is_pure(const MirBody *body, const MirRvalue *rhs) {
    switch (rhs->kind) {
        case MIR_RV_USE:   return is_pure_operand(body, &rhs->use);
        case MIR_RV_CAST:  return is_pure_operand(body, &rhs->cast_from);
        case MIR_RV_UNARY: return is_pure_operand(body, &rhs->unary.operand);
        case MIR_RV_REF:
        case MIR_RV_GLOBAL_ADDR:
        case MIR_RV_FUNC_ADDR: return true;
        default: return false;
    }
}

static void optimize_body(MirBody *body) {
    LocalInfo *info = xcalloc((size_t)body->local_count + 1, sizeof(LocalInfo));
    count_uses(body, info);

    // One constant may make another, so go on until there are no new ones
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t b = 0; b < body->block_count; b++) {
            MirBasicBlock *bb = &body->blocks[b];
            for (int i = 0; i < bb->stmt_count; i++) {
                MirStmt *st = &bb->stmts[i];
                if (st->kind != MIR_STMT_ASSIGN) continue;
                replace_operands(info, st);
                MirPlace lhs = st->assign.lhs;
                if (lhs.deref || lhs.field) continue;
                HirType *type = body->locals[lhs.local].type;
                long long val = 0;
                if (!fold_rvalue(&st->assign.rhs, type, &val)) continue;
                st->assign.rhs = (MirRvalue){
                    .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = type, .int_val = val }
                };
                LocalInfo *to = &info[lhs.local];
                if (to->is_const || to->in_memory || to->sets != 1 || body->locals[lhs.local].is_param ||
                    (body->has_volatile && !body->locals[lhs.local].is_temp)) continue;
                to->is_const = changed = true;
                to->val = val;
            }
            MirTerminator *term = &bb->terminator;
            if (term->kind == MIR_TERM_RETURN && term->has_return_val) replace_operand(info, &term->return_val);
            if (term->kind == MIR_TERM_SWITCH_INT) {
                replace_operand(info, &term->switch_int.cond);
                if (is_const_int(&term->switch_int.cond)) {
                    MirBlockId to = term->switch_int.cond.int_val ? term->switch_int.then_bb : term->switch_int.else_bb;
                    *term = (MirTerminator){ .kind = MIR_TERM_GOTO, .span = term->span, .goto_target = to };
                }
            }
        }
    }

    // Leave out what nothing reads any more
    for (bool changed = true; changed;) {
        changed = false;
        count_uses(body, info);
        for (uint32_t b = 0; b < body->block_count; b++) {
            MirBasicBlock *bb = &body->blocks[b];
            int kept = 0;
            for (int i = 0; i < bb->stmt_count; i++) {
                const MirStmt *st = &bb->stmts[i];
                bool is_dead = st->kind == MIR_STMT_STORAGE_DEAD;
                if (st->kind == MIR_STMT_ASSIGN && !st->assign.lhs.deref && !st->assign.lhs.field) {
                    const LocalInfo *to = &info[st->assign.lhs.local];
                    is_dead = to->uses == 0 && !to->in_memory && is_pure(body, &st->assign.rhs) &&
                              (to->is_const || body->locals[st->assign.lhs.local].is_temp);
                    changed = changed || is_dead;
                }
                if (!is_dead) bb->stmts[kept++] = *st;
            }
            bb->stmt_count = kept;
        }
    }
    free(info);
}

void mir_optimize(MirModule *mir) {
    for (int i = 0; i < mir->body_count; i++) optimize_body(mir->bodies[i]);
}
