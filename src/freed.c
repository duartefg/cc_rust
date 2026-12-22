#include "mir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Finds uses of memory that was freed through a member of a struct behind a pointer:
//
//     int *p = v->data;
//     clear(v);          // free(v->data)
//     return *p;
//
// The other checks follow the memory that a function owns. What `v` points to belongs to the
// caller, so this follows the values of members such as `v->data`: which locals hold them, and
// whether they have been freed, here or in a function of this file. Only memory that is freed
// on every path to its use is reported. The one exception is a member that a function may
// `realloc()`, as in `push(v, x)`: nobody can rely on it staying where it is.

#define MAX_MEMBERS 64
#define MAX_SUMMARY 8

// The value of the pointer at byte `offset` of what pointer local `base` points to
typedef struct {
    MirLocalId base;
    size_t offset;
    const HirField *field;   // NULL for `*base`
} Member;

typedef struct {
    int param;
    size_t offset;
    const HirField *field;
} ParamMember;

typedef struct {
    ParamMember items[MAX_SUMMARY];
    int count;
} ParamMembers;

// Where pointers may be stored: bytes `lo` to `hi` of any struct of type `def`, or, if that is
// NULL, of anything else
typedef struct {
    const HirStructDef *def;
    size_t lo, hi;
} Stored;

// What a function of this file does with the members of what its parameters point to
typedef struct {
    ParamMembers freed;    // The memory they led to at the start is freed, or may be moved
    ParamMembers dangling; // At the end, they still point to freed memory
    ParamMembers used;     // The memory they led to at the start is used or freed, if they are not null
    ParamMembers nulled;   // At the end, they are null
    ParamMembers result;   // The result is one of these, or was computed from it
    Stored stored[MAX_SUMMARY];   // Where it may store pointers, also in functions that it calls
    int stored_count;
    bool stores_little;    // `stored` is all
} Summary;

// What is known at one place in a function. All but `freed` holds on every path to it.
typedef struct {
    bool is_reached;
    uint64_t gone;         // Per member: what it points to has been freed, or it is null
    uint64_t freed;        // It has been freed on some path
    uint64_t null;         // It is null, so that `free()` does nothing
    uint64_t maybe_null;   // NULL may have been stored in it through another pointer, on some path
    uint64_t moved;        // It has been passed to realloc(), and not been set since
    uint64_t original;     // It has not been set since the function started
    uint64_t used;         // Its value at the start of the function has been used, or is null
    uint64_t was_gone;     // `gone`, `freed` for its value at the start of the function
    uint64_t was_freed;
    uint64_t was_moved;    // On some path
    uint64_t *holds;       // Per local: the members whose value it has, or was computed from
    uint8_t *stale;        // Per local: 1 + the member whose freed memory it points to, or 0
} State;

// What is known of the functions of the file: one summary per body
typedef struct {
    Summary *items;
} Summaries;

typedef struct {
    const MirModule *mir;
    const Summaries *summaries;
    const MirBody *body;
    Member members[MAX_MEMBERS];
    int member_count;
    Span freed_at[MAX_MEMBERS];
    MirLocalId *same_as;   // Per local: the variable that this temporary is a copy of, or itself
    bool *in_memory;       // Per local: its address is taken
    int *sets;
    DiagEngine *diag;      // NULL while the summaries are made
    bool *reported;        // Per local
} Ctx;

static bool is_pointer(const HirType *t) { return t && t->kind == HIR_TY_POINTER; }

static const HirType *place_type(const MirBody *body, MirPlace p) {
    if (p.field) return p.field->type;
    const HirType *t = body->locals[p.local].type;
    return p.deref && is_pointer(t) ? t->pointee : t;
}

static bool is_call_of(const MirRvalue *rhs, const char *name) {
    return rhs->kind == MIR_RV_CALL && !rhs->call.is_indirect && strcmp(rhs->call.func_name, name) == 0;
}

static const Summary *find_summary(const Ctx *cx, const MirRvalue *call) {
    for (int i = 0; i < cx->mir->body_count && !call->call.is_indirect; i++) {
        const MirBody *body = cx->mir->bodies[i];
        if (body->name == call->call.func_name && body->block_count > 0 &&
            body->blocks[0].terminator.kind != MIR_TERM_NONE) return &cx->summaries->items[i];
    }
    return NULL;
}

// ---- Members ----

// The number of a member, or -1. With `add`, one that is new is added if there is room.
static int find_member(Ctx *cx, MirLocalId base, size_t offset, const HirField *field, bool add) {
    base = cx->same_as[base];
    if (cx->body->locals[base].is_temp || cx->in_memory[base] || !is_pointer(cx->body->locals[base].type)) return -1;
    for (int m = 0; m < cx->member_count; m++) {
        if (cx->members[m].base == base && cx->members[m].offset == offset) return m;
    }
    if (!add || cx->member_count == MAX_MEMBERS) return -1;
    cx->members[cx->member_count] = (Member){ base, offset, field };
    return cx->member_count++;
}

static int member_of_place(Ctx *cx, MirPlace p, bool add) {
    if (!p.deref || !is_pointer(place_type(cx->body, p))) return -1;
    return find_member(cx, p.local, p.field ? p.field->offset : 0, p.field, add);
}

// The member of the caller's that `pm` of a called function is
static int member_of_arg(Ctx *cx, const MirRvalue *call, const ParamMember *pm, bool add) {
    if (pm->param >= call->call.arg_count) return -1;
    MirOperand arg = call->call.args[pm->param];
    if (arg.kind != MIR_OP_COPY || arg.place.deref || arg.place.field) return -1;
    return find_member(cx, arg.place.local, pm->offset, pm->field, add);
}


static bool is_plain_copy(const MirStmt *st) {
    if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) return false;
    const MirRvalue *rhs = &st->assign.rhs;
    const MirOperand *from = rhs->kind == MIR_RV_USE ? &rhs->use : rhs->kind == MIR_RV_CAST ? &rhs->cast_from : NULL;
    return from && from->kind == MIR_OP_COPY && !from->place.deref && !from->place.field && is_pointer(from->type);
}

static void add_operand(Ctx *cx, MirOperand op) {
    if (op.kind == MIR_OP_COPY) member_of_place(cx, op.place, true);
}

static void find_members(Ctx *cx) {
    const MirBody *body = cx->body;
    for (uint32_t l = 0; l < body->local_count; l++) cx->same_as[l] = l;
    for (uint32_t b = 0; b < body->block_count; b++) {
        for (int i = 0; i < body->blocks[b].stmt_count; i++) {
            MirUses it = mir_stmt_uses(&body->blocks[b].stmts[i]);
            for (MirUse u; mir_next_use(&it, &u);) {
                if (u.kind == MIR_USE_SET) cx->sets[u.local]++;
                if (u.kind == MIR_USE_MEMORY) cx->in_memory[u.local] = true;
            }
        }
    }
    for (uint32_t b = 0; b < body->block_count; b++) {
        for (int i = 0; i < body->blocks[b].stmt_count; i++) {
            const MirStmt *st = &body->blocks[b].stmts[i];
            if (!is_plain_copy(st)) continue;
            MirLocalId to = st->assign.lhs.local;
            const MirRvalue *rhs = &st->assign.rhs;
            if (body->locals[to].is_temp && cx->sets[to] == 1 && !cx->in_memory[to]) {
                cx->same_as[to] = (rhs->kind == MIR_RV_USE ? rhs->use : rhs->cast_from).place.local;
            }
        }
    }
    for (uint32_t l = 0; l < body->local_count; l++) {   // A copy of a copy
        for (int hops = 0; hops < 8 && cx->same_as[l] != cx->same_as[cx->same_as[l]]; hops++) {
            cx->same_as[l] = cx->same_as[cx->same_as[l]];
        }
    }
    for (uint32_t b = 0; b < body->block_count; b++) {
        for (int i = 0; i < body->blocks[b].stmt_count; i++) {
            const MirStmt *st = &body->blocks[b].stmts[i];
            if (st->kind != MIR_STMT_ASSIGN) continue;
            const MirRvalue *rhs = &st->assign.rhs;
            if (rhs->kind == MIR_RV_USE) add_operand(cx, rhs->use);
            if (rhs->kind == MIR_RV_CAST) add_operand(cx, rhs->cast_from);
            if (rhs->kind == MIR_RV_BINARY) add_operand(cx, rhs->binary.lhs);
            for (int a = 0; rhs->kind == MIR_RV_CALL && a < rhs->call.arg_count; a++) add_operand(cx, rhs->call.args[a]);
            const Summary *sum = rhs->kind == MIR_RV_CALL ? find_summary(cx, rhs) : NULL;
            for (int k = 0; sum && k < sum->freed.count; k++) member_of_arg(cx, rhs, &sum->freed.items[k], true);
            for (int k = 0; sum && k < sum->used.count; k++) member_of_arg(cx, rhs, &sum->used.items[k], true);
            for (int k = 0; sum && k < sum->nulled.count; k++) member_of_arg(cx, rhs, &sum->nulled.items[k], true);
            for (int k = 0; sum && k < sum->result.count; k++) member_of_arg(cx, rhs, &sum->result.items[k], true);
        }
        const MirTerminator *end = &body->blocks[b].terminator;
        if (end->kind == MIR_TERM_RETURN && end->has_return_val) add_operand(cx, end->return_val);
        if (end->kind == MIR_TERM_SWITCH_INT) add_operand(cx, end->switch_int.cond);
    }
}

// ---- States ----

static State new_state(const MirBody *body) {
    return (State){ .holds = xcalloc((size_t)body->local_count + 1, sizeof(uint64_t)),
                    .stale = xcalloc((size_t)body->local_count + 1, sizeof(uint8_t)) };
}

static void free_state(State *st) {
    free(st->holds);
    free(st->stale);
}

static void copy_state(const MirBody *body, State *to, const State *from) {
    uint64_t *holds = to->holds;
    uint8_t *stale = to->stale;
    memcpy(holds, from->holds, body->local_count * sizeof(uint64_t));
    memcpy(stale, from->stale, body->local_count * sizeof(uint8_t));
    *to = *from;
    to->holds = holds;
    to->stale = stale;
}

static bool keep_only(uint64_t *to, uint64_t from) {
    uint64_t before = *to;
    *to &= from;
    return *to != before;
}

static bool add_all(uint64_t *to, uint64_t from) {
    uint64_t before = *to;
    *to |= from;
    return *to != before;
}

static bool join_state(const MirBody *body, State *to, const State *from) {
    if (!to->is_reached) {
        copy_state(body, to, from);
        return true;
    }
    bool changed = keep_only(&to->gone, from->gone);
    changed |= add_all(&to->freed, from->freed);
    changed |= keep_only(&to->null, from->null);
    changed |= add_all(&to->maybe_null, from->maybe_null);
    changed |= keep_only(&to->moved, from->moved);
    changed |= keep_only(&to->original, from->original);
    changed |= keep_only(&to->used, from->used);
    changed |= keep_only(&to->was_gone, from->was_gone);
    changed |= add_all(&to->was_freed, from->was_freed);
    changed |= add_all(&to->was_moved, from->was_moved);
    for (uint32_t l = 0; l < body->local_count; l++) {
        changed |= keep_only(&to->holds[l], from->holds[l]);
        if (to->stale[l] && to->stale[l] != from->stale[l]) {
            to->stale[l] = 0;
            changed = true;
        }
    }
    return changed;
}

// ---- Transfer ----

static void member_name(const Ctx *cx, int m, char *out, size_t size) {
    const Member *mb = &cx->members[m];
    const char *base = cx->body->locals[mb->base].name;
    const HirType *ptr = cx->body->locals[mb->base].type;
    char path[96];
    if (mb->field && ptr && ptr->kind == HIR_TY_POINTER &&
        mir_field_path(ptr->pointee, mb->field->offset, mb->field->type, path, sizeof(path))) {
        snprintf(out, size, "%s->%s", base, path + 1);   // Without the first `.`
    } else if (mb->field) {
        snprintf(out, size, "%s->%s", base, mb->field->name);
    } else {
        snprintf(out, size, "*%s", base);
    }
}

static void report_freed_at(const Ctx *cx, int m) {
    char name[128], msg[400];
    member_name(cx, m, name, sizeof(name));
    snprintf(msg, sizeof(msg), "the memory of `%s` is freed or moved here", name);
    diag_emit(cx->diag, DIAG_NOTE, cx->freed_at[m], msg, "freed or moved here");
}

// `callee` uses what member `m` points to, which is freed memory
static void report_call(Ctx *cx, int m, const char *callee, Span span) {
    MirLocalId base = cx->members[m].base;
    if (!cx->diag || cx->reported[base]) return;
    cx->reported[base] = true;
    char name[128], msg[400];
    member_name(cx, m, name, sizeof(name));
    snprintf(msg, sizeof(msg), "`%s` uses or frees `%s` after it was freed", callee, name);
    diag_emit(cx->diag, DIAG_ERROR, span, msg, "this memory may be gone");
    report_freed_at(cx, m);
}

// Memory of member `stale - 1` is used through `local`: that is the base of the member itself
// if it is read directly, as in `free(v->data)`
static void report(Ctx *cx, uint8_t stale, MirLocalId local, Span span, bool is_free) {
    int m = stale - 1;
    if (m < 0 || !cx->diag) return;
    MirLocalId named = cx->same_as[local];
    if (cx->reported[named]) return;
    cx->reported[named] = true;
    const Member *member = &cx->members[m];
    char name[128], msg[400];
    member_name(cx, m, name, sizeof(name));
    if (cx->body->locals[named].is_temp || named == member->base) {
        snprintf(msg, sizeof(msg), is_free ? "`%s` is freed twice" : "use of `%s` after it was freed", name);
    } else {
        snprintf(msg, sizeof(msg), "use of `%s` after `%s`, which it was copied from, was freed",
                 cx->body->locals[named].name, name);
    }
    diag_emit(cx->diag, DIAG_ERROR, span, msg, is_free ? "freed again here" : "this memory may be gone");
    report_freed_at(cx, m);
}

static void check_place(Ctx *cx, State *st, MirPlace p, Span span) {
    if (!p.deref) return;
    st->used |= st->holds[p.local] & st->original;
    report(cx, st->stale[p.local], p.local, span, false);
}

static void check_operand(Ctx *cx, State *st, MirOperand op, Span span) {
    if (op.kind == MIR_OP_COPY) check_place(cx, st, op.place, span);
}

// Every local that has the value of member `m` now points to freed memory
static void make_stale(Ctx *cx, State *st, int m, Span span) {
    cx->freed_at[m] = span;
    for (uint32_t l = 0; l < cx->body->local_count; l++) {
        if (!(st->holds[l] >> m & 1)) continue;
        st->stale[l] = (uint8_t)(m + 1);
        st->holds[l] = 0;
    }
}

static void free_member(Ctx *cx, State *st, int m, Span span) {
    uint64_t bit = (uint64_t)1 << m;
    if (st->null & bit) return;
    make_stale(cx, st, m, span);
    if (st->maybe_null & bit) return;   // Then this may do nothing, and so may the next free()
    st->gone |= bit;
    st->freed |= bit;
    st->used |= st->original & bit;
    st->was_gone |= st->original & bit;
    st->was_freed |= st->original & bit;
}

// The members in `set` have other values now, or may have
static void forget_members(Ctx *cx, State *st, uint64_t set) {
    st->gone &= ~set;
    st->freed &= ~set;
    st->null &= ~set;
    st->maybe_null &= ~set;
    st->moved &= ~set;
    st->original &= ~set;
    for (uint32_t l = 0; l < cx->body->local_count; l++) st->holds[l] &= ~set;
}

// The members that a store may change. Offsets can only be compared in structs of the same
// type: after `char **q = &v->data;`, `*q` is `v->data`.
static uint64_t stored_members(const Ctx *cx, Stored to) {
    uint64_t set = 0;
    for (int k = 0; k < cx->member_count; k++) {
        const HirType *in = cx->body->locals[cx->members[k].base].type->pointee;
        bool is_same = to.def && in->kind == HIR_TY_STRUCT && in->struct_def == to.def;
        if (!is_same || (cx->members[k].offset < to.hi && to.lo < cx->members[k].offset + 8)) set |= (uint64_t)1 << k;
    }
    return set;
}

static void set_null(State *st, int m) {
    st->gone |= (uint64_t)1 << m;
    st->null |= (uint64_t)1 << m;
}

// A store in memory: also through another pointer to the same struct
static void store(Ctx *cx, State *st, MirPlace p, bool is_null, Span span) {
    const HirType *ty = place_type(cx->body, p);
    size_t lo = p.field ? p.field->offset : 0, hi = lo + (ty ? ty->size : 1);
    if (ty && !is_pointer(ty) && ty->kind != HIR_TY_STRUCT && ty->kind != HIR_TY_ARRAY) return;
    int m = member_of_place(cx, p, false);
    if (m >= 0 && (st->moved >> m & 1)) {   // `v->data = realloc(v->data, n)`
        make_stale(cx, st, m, span);
        st->was_moved |= st->original & (uint64_t)1 << m;
    }
    const HirType *in = cx->body->locals[p.local].type->pointee;
    uint64_t set = stored_members(cx, (Stored){ in->kind == HIR_TY_STRUCT ? in->struct_def : NULL, lo, hi });
    if (m >= 0) set |= (uint64_t)1 << m;
    forget_members(cx, st, set);
    if (is_null) st->maybe_null |= m >= 0 ? set & ~((uint64_t)1 << m) : set;
    if (is_null && m >= 0) set_null(st, m);
}

typedef struct { uint64_t holds; uint8_t stale; } Value;

static Value read_operand(Ctx *cx, const State *st, MirOperand op) {
    Value v = {0};
    if (op.kind != MIR_OP_COPY || !is_pointer(op.type)) return v;
    if (!op.place.deref) {
        if (op.place.field || cx->in_memory[op.place.local]) return v;
        return (Value){ st->holds[op.place.local], st->stale[op.place.local] };
    }
    int m = member_of_place(cx, op.place, false);
    if (m < 0) return v;
    if (st->gone & st->freed & (uint64_t)1 << m) v.stale = (uint8_t)(m + 1);
    else v.holds = (uint64_t)1 << m;
    return v;
}

static Value call_transfer(Ctx *cx, State *st, const MirRvalue *rhs, Span span) {
    Value result = {0};
    bool is_free = is_call_of(rhs, "free");
    for (int a = 0; a < rhs->call.arg_count; a++) {
        MirOperand arg = rhs->call.args[a];
        check_operand(cx, st, arg, span);
        bool is_vararg = rhs->call.has_varargs && a >= rhs->call.fixed_arg_count;
        if (is_vararg) continue;
        Value v = read_operand(cx, st, arg);
        report(cx, v.stale, arg.place.local, span, is_free);
        if (find_summary(cx, rhs) == NULL && !rhs->call.is_indirect && mir_is_harmless_libc(rhs)) st->used |= v.holds & st->original;
    }
    if (is_free || is_call_of(rhs, "realloc")) {
        uint64_t set = rhs->call.arg_count > 0 ? read_operand(cx, st, rhs->call.args[0]).holds : 0;
        for (int m = 0; m < cx->member_count; m++) {
            if (!(set >> m & 1)) continue;
            if (is_free) free_member(cx, st, m, span);
            else st->moved |= (uint64_t)1 << m;
        }
        return result;
    }
    const Summary *sum = find_summary(cx, rhs);
    if (!sum) {
        if (!mir_is_harmless_libc(rhs)) forget_members(cx, st, ~(uint64_t)0);
        return result;
    }
    for (int k = 0; k < sum->used.count; k++) {
        int m = member_of_arg(cx, rhs, &sum->used.items[k], false);
        if (m < 0) continue;
        if (st->gone & st->freed & (uint64_t)1 << m) report_call(cx, m, rhs->call.func_name, span);
        st->used |= st->original & (uint64_t)1 << m;
    }
    for (int k = 0; k < sum->freed.count; k++) {
        int m = member_of_arg(cx, rhs, &sum->freed.items[k], false);
        if (m < 0 || st->null >> m & 1) continue;
        make_stale(cx, st, m, span);
        if (st->original >> m & 1) st->was_moved |= (uint64_t)1 << m;
    }
    uint64_t was_null = st->null;
    if (!sum->stores_little) forget_members(cx, st, ~(uint64_t)0);
    for (int k = 0; k < sum->stored_count; k++) forget_members(cx, st, stored_members(cx, sum->stored[k]));
    for (int k = 0; k < sum->dangling.count; k++) {
        int m = member_of_arg(cx, rhs, &sum->dangling.items[k], false);
        if (m < 0 || was_null >> m & 1) continue;
        st->gone |= (uint64_t)1 << m;
        st->freed |= (uint64_t)1 << m;
        cx->freed_at[m] = span;
    }
    for (int k = 0; k < sum->nulled.count; k++) {
        int m = member_of_arg(cx, rhs, &sum->nulled.items[k], false);
        if (m >= 0) set_null(st, m);
    }
    for (int k = 0; k < sum->result.count; k++) {
        int m = member_of_arg(cx, rhs, &sum->result.items[k], false);
        if (m < 0) continue;
        if (st->gone & st->freed & (uint64_t)1 << m) result.stale = (uint8_t)(m + 1);
        else result.holds |= (uint64_t)1 << m;
    }
    return result;
}

static void transfer(Ctx *cx, State *st, const MirStmt *stmt) {
    if (stmt->kind != MIR_STMT_ASSIGN) return;
    const MirRvalue *rhs = &stmt->assign.rhs;
    MirPlace lhs = stmt->assign.lhs;
    Value v = {0};
    switch (rhs->kind) {
        case MIR_RV_USE:
            check_operand(cx, st, rhs->use, stmt->span);
            v = read_operand(cx, st, rhs->use);
            break;
        case MIR_RV_CAST:
            check_operand(cx, st, rhs->cast_from, stmt->span);
            v = read_operand(cx, st, rhs->cast_from);
            break;
        case MIR_RV_BINARY:
            check_operand(cx, st, rhs->binary.lhs, stmt->span);
            check_operand(cx, st, rhs->binary.rhs, stmt->span);
            v = read_operand(cx, st, rhs->binary.lhs);
            break;
        case MIR_RV_UNARY:
            check_operand(cx, st, rhs->unary.operand, stmt->span);
            break;
        case MIR_RV_REF:
            // `&p->n` points into the same memory as `p`
            if (rhs->ref_place.deref && !cx->in_memory[rhs->ref_place.local]) {
                v = (Value){ st->holds[rhs->ref_place.local], st->stale[rhs->ref_place.local] };
            }
            break;
        case MIR_RV_CALL:
            v = call_transfer(cx, st, rhs, stmt->span);
            break;
        default:
            break;
    }
    if (lhs.deref) {
        check_place(cx, st, lhs, stmt->span);
        bool is_null = rhs->kind == MIR_RV_USE && rhs->use.kind == MIR_OP_CONST_INT && rhs->use.int_val == 0;
        store(cx, st, lhs, is_null, stmt->span);
        return;
    }
    if (lhs.field) return;
    if (!is_pointer(cx->body->locals[lhs.local].type)) return;
    // `t = t->next;`: the members of `*t` are those of another struct now
    uint64_t of_old = 0;
    for (int m = 0; m < cx->member_count; m++) {
        if (cx->members[m].base == lhs.local) of_old |= (uint64_t)1 << m;
    }
    if (of_old) {
        forget_members(cx, st, of_old);
        for (uint32_t l = 0; l < cx->body->local_count; l++) {
            if (st->stale[l] && of_old >> (st->stale[l] - 1) & 1 && l != lhs.local) st->stale[l] = 0;
        }
        if (v.stale && of_old >> (v.stale - 1) & 1) v.stale = 0;
        v.holds &= ~of_old;
    }
    st->holds[lhs.local] = v.holds;
    st->stale[lhs.local] = v.stale;
}

// The members that are null if the block's condition is `*when`, or 0
static uint64_t null_members(Ctx *cx, const State *st, const MirBasicBlock *bb, bool *when) {
    if (bb->terminator.kind != MIR_TERM_SWITCH_INT) return 0;
    MirOperand cond = bb->terminator.switch_int.cond;
    *when = false;   // `if (p)`
    for (int i = bb->stmt_count - 1; i >= 0 && !is_pointer(cond.type); i--) {
        const MirStmt *s = &bb->stmts[i];
        if (cond.kind != MIR_OP_COPY || cond.place.deref || cond.place.field) return 0;
        if (s->kind != MIR_STMT_ASSIGN || s->assign.lhs.deref || s->assign.lhs.local != cond.place.local) continue;
        const MirRvalue *rhs = &s->assign.rhs;
        if (rhs->kind == MIR_RV_UNARY && rhs->unary.op == TOKEN_BANG) {
            *when = !*when;
            cond = rhs->unary.operand;
        } else if (rhs->kind == MIR_RV_BINARY && rhs->binary.rhs.kind == MIR_OP_CONST_INT &&
                   rhs->binary.rhs.int_val == 0 && is_pointer(rhs->binary.lhs.type) &&
                   (rhs->binary.op == TOKEN_EQUAL_EQUAL || rhs->binary.op == TOKEN_BANG_EQUAL)) {
            if (rhs->binary.op == TOKEN_EQUAL_EQUAL) *when = !*when;
            cond = rhs->binary.lhs;
        } else {
            return 0;
        }
    }
    return is_pointer(cond.type) ? read_operand(cx, st, cond).holds : 0;
}

// Goes through a block from `st` on. Returns false if its end is never reached.
static bool walk_block(Ctx *cx, State *st, const MirBasicBlock *bb) {
    for (int i = 0; i < bb->stmt_count; i++) {
        transfer(cx, st, &bb->stmts[i]);
        const MirStmt *s = &bb->stmts[i];
        if (s->kind == MIR_STMT_ASSIGN && s->assign.rhs.kind == MIR_RV_CALL && s->assign.rhs.call.is_noreturn) return false;
    }
    if (bb->terminator.kind == MIR_TERM_SWITCH_INT) check_operand(cx, st, bb->terminator.switch_int.cond, bb->terminator.span);
    if (bb->terminator.kind == MIR_TERM_RETURN && bb->terminator.has_return_val) {
        check_operand(cx, st, bb->terminator.return_val, bb->terminator.span);
    }
    return true;
}

static int param_of(const MirBody *body, MirLocalId local) {
    if (!body->locals[local].is_param) return -1;
    int n = 0;
    for (uint32_t l = 0; l < local; l++) n += body->locals[l].is_param;
    return n;
}

static void add_members(const Ctx *cx, ParamMembers *out, uint64_t set) {
    for (int m = 0; m < cx->member_count && out->count < MAX_SUMMARY; m++) {
        int param = set >> m & 1 ? param_of(cx->body, cx->members[m].base) : -1;
        // What a parameter that is set again points to is not the caller's
        if (param < 0 || cx->sets[cx->members[m].base] > 0) continue;
        out->items[out->count++] = (ParamMember){ param, cx->members[m].offset, cx->members[m].field };
    }
}

static bool add_stored(Summary *out, Stored to) {
    for (int k = 0; k < out->stored_count; k++) {
        Stored *old = &out->stored[k];
        if (old->def == to.def && (!to.def || (old->lo <= to.lo && to.hi <= old->hi))) return true;
    }
    if (out->stored_count == MAX_SUMMARY) return false;
    out->stored[out->stored_count++] = to;
    return true;
}

// Finds where the function may store pointers. Returns false if that can be anywhere.
static bool find_stored(const Ctx *cx, Summary *out) {
    for (uint32_t b = 0; b < cx->body->block_count; b++) {
        const MirBasicBlock *bb = &cx->body->blocks[b];
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN) continue;
            MirPlace lhs = st->assign.lhs;
            const HirType *ty = place_type(cx->body, lhs);
            if (lhs.deref) {
                if (!ty) return false;
                if (is_pointer(ty) || ty->kind == HIR_TY_STRUCT || ty->kind == HIR_TY_ARRAY) {
                    const HirType *in = cx->body->locals[lhs.local].type->pointee;
                    size_t lo = lhs.field ? lhs.field->offset : 0;
                    Stored to = { in->kind == HIR_TY_STRUCT ? in->struct_def : NULL, lo, lo + ty->size };
                    if (!add_stored(out, to)) return false;
                }
            }
            const MirRvalue *rhs = &st->assign.rhs;
            if (rhs->kind != MIR_RV_CALL || is_call_of(rhs, "free") || is_call_of(rhs, "realloc")) continue;
            const Summary *sum = find_summary(cx, rhs);
            if (sum ? !sum->stores_little : !mir_is_harmless_libc(rhs)) return false;
            for (int k = 0; sum && k < sum->stored_count; k++) {
                if (!add_stored(out, sum->stored[k])) return false;
            }
        }
    }
    return true;
}

static Summary check_body(const MirModule *mir, const Summaries *summaries, const MirBody *body, DiagEngine *diag) {
    uint32_t n = body->block_count, locals = body->local_count;
    Ctx cx = { .mir = mir, .summaries = summaries, .body = body };
    Summary out = {0};
    out.stores_little = find_stored(&cx, &out);
    cx.same_as = xmalloc(((size_t)locals + 1) * sizeof(MirLocalId));
    cx.in_memory = xcalloc((size_t)locals + 1, sizeof(bool));
    cx.sets = xcalloc((size_t)locals + 1, sizeof(int));
    cx.reported = xcalloc((size_t)locals + 1, sizeof(bool));
    find_members(&cx);

    if (cx.member_count > 0) {
        State *in = xmalloc(n * sizeof(State)), cur = new_state(body), edge = new_state(body);
        for (uint32_t b = 0; b < n; b++) in[b] = new_state(body);
        in[0].is_reached = true;
        in[0].original = ~(uint64_t)0;
        uint64_t gone = ~(uint64_t)0, freed = 0, still_freed = 0, moved = 0, dangling = ~(uint64_t)0, nulled = ~(uint64_t)0, used = ~(uint64_t)0, result = ~(uint64_t)0;
        for (bool changed = true; changed;) {
            changed = false;
            for (uint32_t b = 0; b < n; b++) {
                if (!in[b].is_reached) continue;
                const MirBasicBlock *bb = &body->blocks[b];
                copy_state(body, &cur, &in[b]);
                if (!walk_block(&cx, &cur, bb)) continue;
                if (bb->terminator.kind == MIR_TERM_GOTO) {
                    changed |= join_state(body, &in[bb->terminator.goto_target], &cur);
                } else if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
                    bool when = false;
                    uint64_t null = null_members(&cx, &cur, bb, &when);
                    for (int k = 0; k < 2; k++) {
                        copy_state(body, &edge, &cur);
                        if ((k == 0) == when) {
                            edge.gone |= null;
                            edge.null |= null;
                            edge.used |= null & edge.original;
                            edge.was_gone |= null & edge.original;
                        }
                        changed |= join_state(body, &in[k == 0 ? bb->terminator.switch_int.then_bb
                                                               : bb->terminator.switch_int.else_bb], &edge);
                    }
                }
            }
        }
        // Everything is known now: report, and see how the function ends
        cx.diag = diag;
        bool returns = false;
        for (uint32_t b = 0; b < n; b++) {
            const MirBasicBlock *bb = &body->blocks[b];
            if (!in[b].is_reached) continue;
            copy_state(body, &cur, &in[b]);
            if (!walk_block(&cx, &cur, bb) || bb->terminator.kind != MIR_TERM_RETURN) continue;
            returns = true;
            gone &= cur.was_gone;
            freed |= cur.was_freed;
            moved |= cur.was_moved;
            dangling &= cur.gone;
            still_freed |= cur.freed;
            nulled &= cur.null;
            used &= cur.used;
            if (!bb->terminator.has_return_val) result = 0;
            else if (bb->terminator.return_val.kind != MIR_OP_CONST_INT) {   // `return NULL;` is fine
                result &= read_operand(&cx, &cur, bb->terminator.return_val).holds;
            }
        }
        if (returns) {
            uint64_t all = cx.member_count == 64 ? ~(uint64_t)0 : ((uint64_t)1 << cx.member_count) - 1;
            add_members(&cx, &out.freed, ((gone & freed) | moved) & all);
            add_members(&cx, &out.dangling, dangling & still_freed & all);
            add_members(&cx, &out.used, used & all);
            add_members(&cx, &out.nulled, nulled & all);
            if (is_pointer(body->return_type)) add_members(&cx, &out.result, result & all);
        }
        for (uint32_t b = 0; b < n; b++) free_state(&in[b]);
        free_state(&cur);
        free_state(&edge);
        free(in);
    }
    free(cx.same_as);
    free(cx.in_memory);
    free(cx.sets);
    free(cx.reported);
    return out;
}

static bool has_code(const MirBody *body) {
    return body->block_count > 0 && body->blocks[0].terminator.kind != MIR_TERM_NONE;
}

static bool same_members(const ParamMembers *a, const ParamMembers *b) {
    if (a->count != b->count) return false;
    for (int i = 0; i < a->count; i++) {
        if (a->items[i].param != b->items[i].param || a->items[i].offset != b->items[i].offset) return false;
    }
    return true;
}

void mir_check_freed_members(const MirModule *mir, DiagEngine *diag) {
    Summaries summaries = { xcalloc((size_t)mir->body_count + 1, sizeof(Summary)) };
    // A function may call others that come later. A few rounds are enough for real programs,
    // and with less known, less is reported.
    bool changed = true;
    for (int round = 0; round < 8 && changed; round++) {
        changed = false;
        for (int i = 0; i < mir->body_count; i++) {
            if (!has_code(mir->bodies[i])) continue;
            Summary now = check_body(mir, &summaries, mir->bodies[i], NULL);
            const Summary *was = &summaries.items[i];
            changed = changed || !same_members(&now.freed, &was->freed) || !same_members(&now.dangling, &was->dangling) ||
                      !same_members(&now.nulled, &was->nulled) || !same_members(&now.result, &was->result) || now.stores_little != was->stores_little ||
                      now.stored_count != was->stored_count || !same_members(&now.used, &was->used);
            summaries.items[i] = now;
        }
    }
    for (int i = 0; i < mir->body_count; i++) {
        if (has_code(mir->bodies[i])) check_body(mir, &summaries, mir->bodies[i], diag);
    }
    free(summaries.items);
}
