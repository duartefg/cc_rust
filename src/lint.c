#include "lint.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// 1. LINT CONTEXT
// ============================================================================

typedef struct {
    bool has_break;     // A `break` targets this loop/switch
} BreakFrame;

typedef struct {
    DiagEngine *diag;
    const HirFunction *fn;

    // Per-local usage, indexed by HIR local id
    uint32_t local_count;
    uint32_t *reads;
    uint32_t *writes;       // Assignments after the declaration
    bool *declared;
    InternedStr *names;
    Span *spans;

    BreakFrame frames[64];
    int frame_top;

    // Call graph (for dead_code): calls[i] lists the callee names of function i
    InternedStr *callees;
    int callee_count;
    int callee_cap;
} LintCtx;

typedef enum { USE_READ, USE_WRITE } UseMode;

static bool is_int_like(const HirType *t) {
    return t && (t->kind == HIR_TY_INT || t->kind == HIR_TY_CHAR);
}

static void record_callee(LintCtx *cx, InternedStr name) {
    for (int i = 0; i < cx->callee_count; i++) {
        if (cx->callees[i] == name) return;
    }
    if (cx->callee_count == cx->callee_cap) {
        cx->callee_cap = cx->callee_cap ? cx->callee_cap * 2 : 16;
        cx->callees = realloc(cx->callees, sizeof(InternedStr) * (size_t)cx->callee_cap);
    }
    cx->callees[cx->callee_count++] = name;
}

// ============================================================================
// 2. CONSTANT EVALUATION (`arithmetic_overflow`, `unconditional_panic`)
// ============================================================================

// Folds integer constant expressions. Fails (returns false) on anything
// non-constant and on operations that overflow or divide by zero, so a
// single bad sub-expression is reported once, not at every enclosing node.
static bool const_eval(const HirExpr *e, long long *out) {
    if (!e || !is_int_like(e->type)) return false;
    switch (e->kind) {
        case HIR_EXPR_INT_LIT:
            if (e->int_val > INT_MAX) return false;
            *out = e->int_val;
            return true;
        case HIR_EXPR_UNARY: {
            long long v;
            if (e->unary.operand->kind == HIR_EXPR_INT_LIT && e->unary.op == TOKEN_MINUS &&
                e->unary.operand->int_val == (long long)INT_MAX + 1) {
                *out = INT_MIN; // `-2147483648` is in range
                return true;
            }
            if (!const_eval(e->unary.operand, &v)) return false;
            switch (e->unary.op) {
                case TOKEN_MINUS: if (v == INT_MIN) return false; *out = -v; return true;
                case TOKEN_TILDE: *out = ~v; return true;
                case TOKEN_BANG:  *out = !v; return true;
                default: return false;
            }
        }
        case HIR_EXPR_BINARY: {
            long long a, b, r;
            if (!const_eval(e->binary.lhs, &a) || !const_eval(e->binary.rhs, &b)) return false;
            switch (e->binary.op) {
                case TOKEN_PLUS:    r = a + b; break;
                case TOKEN_MINUS:   r = a - b; break;
                case TOKEN_STAR:    r = a * b; break;
                case TOKEN_SLASH:   if (b == 0) return false; r = a / b; break;
                case TOKEN_PERCENT: if (b == 0) return false; r = a % b; break;
                case TOKEN_AMPERSAND: r = a & b; break;
                case TOKEN_PIPE:      r = a | b; break;
                case TOKEN_CARET:     r = a ^ b; break;
                case TOKEN_LSHIFT:
                    if (b < 0 || b >= 32) return false;
                    r = (long long)(int)((unsigned)a << b); // Wraps, like Rust's `<<`
                    break;
                case TOKEN_RSHIFT:
                    if (b < 0 || b >= 32) return false;
                    r = a >> b;
                    break;
                case TOKEN_EQUAL_EQUAL: r = a == b; break;
                case TOKEN_BANG_EQUAL:  r = a != b; break;
                case TOKEN_LT:          r = a < b;  break;
                case TOKEN_LT_EQUAL:    r = a <= b; break;
                case TOKEN_GT:          r = a > b;  break;
                case TOKEN_GT_EQUAL:    r = a >= b; break;
                case TOKEN_AMP_AMP:     r = a && b; break;
                case TOKEN_PIPE_PIPE:   r = a || b; break;
                default: return false;
            }
            if (r < INT_MIN || r > INT_MAX) return false;
            *out = r;
            return true;
        }
        default:
            return false;
    }
}

static const char *op_text(TokenType op) {
    switch (op) {
        case TOKEN_PLUS:    return "+";
        case TOKEN_MINUS:   return "-";
        case TOKEN_STAR:    return "*";
        case TOKEN_SLASH:   return "/";
        case TOKEN_PERCENT: return "%";
        default:            return "?";
    }
}

static TokenType compound_to_binop(TokenType op) {
    switch (op) {
        case TOKEN_PLUS_EQUAL:    return TOKEN_PLUS;
        case TOKEN_MINUS_EQUAL:   return TOKEN_MINUS;
        case TOKEN_STAR_EQUAL:    return TOKEN_STAR;
        case TOKEN_SLASH_EQUAL:   return TOKEN_SLASH;
        case TOKEN_PERCENT_EQUAL: return TOKEN_PERCENT;
        case TOKEN_LSHIFT_EQUAL:  return TOKEN_LSHIFT;
        case TOKEN_RSHIFT_EQUAL:  return TOKEN_RSHIFT;
        default:                  return TOKEN_ERROR;
    }
}

// Checks `lhs op rhs` where `rhs` (and maybe `lhs`) are constant
static void check_int_binop(LintCtx *cx, Span span, TokenType op,
                            const HirExpr *lhs, const HirExpr *rhs) {
    long long a = 0, b;
    if (!const_eval(rhs, &b)) return;
    bool lhs_const = lhs && const_eval(lhs, &a);
    char label[160];

    if ((op == TOKEN_SLASH || op == TOKEN_PERCENT) && b == 0) {
        snprintf(label, sizeof(label), op == TOKEN_SLASH
                     ? "attempt to divide by zero"
                     : "attempt to calculate the remainder with a divisor of zero");
        diag_lint(cx->diag, LINT_UNCONDITIONAL_PANIC, span,
                  "this operation will panic at runtime", label, NULL);
        return;
    }
    if ((op == TOKEN_LSHIFT || op == TOKEN_RSHIFT) && (b < 0 || b >= 32)) {
        snprintf(label, sizeof(label), "attempt to shift %s by `%lld`, which would overflow",
                 op == TOKEN_LSHIFT ? "left" : "right", b);
        diag_lint(cx->diag, LINT_ARITHMETIC_OVERFLOW, span,
                  "this arithmetic operation will overflow", label, NULL);
        return;
    }
    if (!lhs_const) return;

    long long r;
    switch (op) {
        case TOKEN_PLUS:    r = a + b; break;
        case TOKEN_MINUS:   r = a - b; break;
        case TOKEN_STAR:    r = a * b; break;
        case TOKEN_SLASH:   r = a / b; break;
        case TOKEN_PERCENT: r = (a == INT_MIN && b == -1) ? (long long)INT_MAX + 1 : a % b; break;
        default: return;
    }
    if (r < INT_MIN || r > INT_MAX) {
        snprintf(label, sizeof(label), "attempt to compute `%lld %s %lld`, which would overflow",
                 a, op_text(op), b);
        diag_lint(cx->diag, LINT_ARITHMETIC_OVERFLOW, span,
                  "this arithmetic operation will overflow", label, NULL);
    }
}

static void check_literal(LintCtx *cx, const HirExpr *e, bool negated) {
    if (e->type->kind != HIR_TY_INT) return;
    long long limit = negated ? (long long)INT_MAX + 1 : INT_MAX;
    if (e->int_val <= limit) return;

    char msg[64], note[192];
    snprintf(msg, sizeof(msg), "literal out of range for `int`");
    snprintf(note, sizeof(note),
             "the literal `%s%.*s` does not fit into `int` (`-2147483648..=2147483647`)",
             negated ? "-" : "", e->span.length, e->span.start);
    diag_lint(cx->diag, LINT_OVERFLOWING_LITERALS, e->span, msg, note, NULL);
}

// ============================================================================
// 3. EXPRESSION WALK (variable uses, calls, constant checks)
// ============================================================================

static void walk_expr(LintCtx *cx, const HirExpr *e, UseMode mode) {
    if (!e) return;
    switch (e->kind) {
        case HIR_EXPR_INT_LIT:
            check_literal(cx, e, false);
            break;
        case HIR_EXPR_FLOAT_LIT:
        case HIR_EXPR_STRING_LIT:
            break;
        case HIR_EXPR_VAR:
            if (e->var.local_id < cx->local_count) {
                if (mode == USE_WRITE) cx->writes[e->var.local_id]++;
                else cx->reads[e->var.local_id]++;
            }
            break;
        case HIR_EXPR_ADDR_OF:
        case HIR_EXPR_DEREF:
            walk_expr(cx, e->unary.operand, USE_READ);
            break;
        case HIR_EXPR_UNARY: {
            const HirExpr *inner = e->unary.operand;
            if (e->unary.op == TOKEN_MINUS && inner->kind == HIR_EXPR_INT_LIT) {
                check_literal(cx, inner, true);
                break;
            }
            walk_expr(cx, inner, USE_READ);
            long long v;
            if (e->unary.op == TOKEN_MINUS && is_int_like(e->type) &&
                const_eval(inner, &v) && v == INT_MIN) {
                diag_lint(cx->diag, LINT_ARITHMETIC_OVERFLOW, e->span,
                          "this arithmetic operation will overflow",
                          "attempt to negate `-2147483648`, which would overflow", NULL);
            }
            break;
        }
        case HIR_EXPR_BINARY: {
            walk_expr(cx, e->binary.lhs, USE_READ);
            walk_expr(cx, e->binary.rhs, USE_READ);
            if (e->bounds_len > 0) {
                long long idx;
                if (const_eval(e->binary.rhs, &idx) && (idx < 0 || idx >= e->bounds_len)) {
                    char label[128];
                    snprintf(label, sizeof(label),
                             "index out of bounds: the length is %d but the index is %lld",
                             e->bounds_len, idx);
                    diag_lint(cx->diag, LINT_UNCONDITIONAL_PANIC, e->span,
                              "this operation will panic at runtime", label, NULL);
                }
            } else if (is_int_like(e->type) && is_int_like(e->binary.lhs->type)) {
                check_int_binop(cx, e->span, e->binary.op, e->binary.lhs, e->binary.rhs);
            }
            break;
        }
        case HIR_EXPR_ASSIGN:
            walk_expr(cx, e->assign.target, USE_WRITE);
            walk_expr(cx, e->assign.value, USE_READ);
            if (e->assign.op != TOKEN_EQUAL && is_int_like(e->assign.target->type)) {
                TokenType bin = compound_to_binop(e->assign.op);
                if (bin != TOKEN_ERROR) check_int_binop(cx, e->span, bin, NULL, e->assign.value);
            }
            break;
        case HIR_EXPR_CALL:
            record_callee(cx, e->call.func_name);
            for (int i = 0; i < e->call.arg_count; i++) {
                walk_expr(cx, e->call.args[i], USE_READ);
            }
            break;
        case HIR_EXPR_FIELD:
            // Writing `s.f = v` writes `s`; reading `s.f` reads `s`
            walk_expr(cx, e->field.base, mode);
            break;
    }
}

// ============================================================================
// 4. STATEMENT WALK (reachability: `unreachable_code`, E0308 missing return)
// ============================================================================

static bool is_diverging_call(const HirExpr *e) {
    if (!e || e->kind != HIR_EXPR_CALL) return false;
    const char *n = e->call.func_name;
    return strcmp(n, "exit") == 0 || strcmp(n, "abort") == 0 || strcmp(n, "_Exit") == 0 ||
           strcmp(n, "__builtin_unreachable") == 0;
}

static void push_frame(LintCtx *cx) {
    if (cx->frame_top + 1 < 64) cx->frames[++cx->frame_top] = (BreakFrame){ false };
}

static bool pop_frame(LintCtx *cx) {
    if (cx->frame_top < 0) return false;
    return cx->frames[cx->frame_top--].has_break;
}

static bool walk_stmt(LintCtx *cx, const HirStmt *s, bool suppress, const HirStmt **diverger);

// Walks a statement sequence; warns on the first statement that cannot be reached.
// Returns whether control can flow past the end of the sequence.
static bool walk_seq(LintCtx *cx, HirStmt **stmts, int count, bool suppress,
                     const HirStmt **diverger) {
    bool completes = true;
    bool warned = suppress;
    const HirStmt *blame = NULL;
    for (int i = 0; i < count; i++) {
        const HirStmt *s = stmts[i];
        if (!s) continue;
        if (!completes && !warned) {
            diag_lint(cx->diag, LINT_UNREACHABLE_CODE, s->span, "unreachable statement",
                      "unreachable statement", NULL);
            if (cx->diag->lint_levels[LINT_UNREACHABLE_CODE] != LINT_LEVEL_ALLOW && blame) {
                diag_emit(cx->diag, DIAG_NOTE, blame->span,
                          "any code following this statement is unreachable", "diverges here");
            }
            warned = true;
        }
        const HirStmt *inner_blame = NULL;
        bool c = walk_stmt(cx, s, warned, &inner_blame);
        if (completes && !c) blame = inner_blame ? inner_blame : s;
        completes = completes && c;
    }
    if (!completes && diverger) *diverger = blame;
    return completes;
}

static bool walk_stmt(LintCtx *cx, const HirStmt *s, bool suppress, const HirStmt **diverger) {
    if (!s) return true;
    switch (s->kind) {
        case HIR_STMT_BLOCK:
            return walk_seq(cx, s->block.stmts, s->block.stmt_count, suppress, diverger);

        case HIR_STMT_LOCAL_DECL: {
            uint32_t id = s->local_decl.local_id;
            if (id < cx->local_count) {
                cx->declared[id] = true;
                cx->names[id] = s->local_decl.name;
                cx->spans[id] = s->local_decl.name_span.file ? s->local_decl.name_span : s->span;
            }
            walk_expr(cx, s->local_decl.init, USE_READ);
            return true;
        }

        case HIR_STMT_EXPR:
            walk_expr(cx, s->expr_stmt.expr, USE_READ);
            return !is_diverging_call(s->expr_stmt.expr);

        case HIR_STMT_IF: {
            walk_expr(cx, s->if_stmt.cond, USE_READ);
            bool t = walk_stmt(cx, s->if_stmt.then_branch, suppress, NULL);
            bool e = s->if_stmt.else_branch ? walk_stmt(cx, s->if_stmt.else_branch, suppress, NULL)
                                            : true;
            return t || e;
        }

        case HIR_STMT_WHILE: {
            walk_expr(cx, s->while_stmt.cond, USE_READ);
            push_frame(cx);
            walk_stmt(cx, s->while_stmt.body, suppress, NULL);
            bool has_break = pop_frame(cx);
            walk_stmt(cx, s->while_stmt.step, true, NULL);
            // `while (1)` / `for (;;)` only exit through `break`, like Rust's `loop`
            long long v;
            if (const_eval(s->while_stmt.cond, &v) && v != 0) return has_break;
            return true;
        }

        case HIR_STMT_SWITCH: {
            walk_expr(cx, s->switch_stmt.cond, USE_READ);
            push_frame(cx);
            bool has_default = false;
            bool last_completes = true;
            for (int c = 0; c < s->switch_stmt.case_count; c++) {
                HirSwitchCase *hc = &s->switch_stmt.cases[c];
                if (hc->is_default) has_default = true;
                // Every case label is reachable through the dispatch
                last_completes = walk_seq(cx, hc->stmts, hc->stmt_count, suppress, NULL);
            }
            bool has_break = pop_frame(cx);
            return !has_default || has_break || last_completes;
        }

        case HIR_STMT_BREAK:
            if (cx->frame_top >= 0) cx->frames[cx->frame_top].has_break = true;
            return false;

        case HIR_STMT_CONTINUE:
            return false;

        case HIR_STMT_RETURN:
            walk_expr(cx, s->return_stmt.value, USE_READ);
            return false;
    }
    return true;
}

// ============================================================================
// 5. PER-FUNCTION AND MODULE-LEVEL CHECKS
// ============================================================================

static void report_unused_locals(LintCtx *cx) {
    for (uint32_t id = 0; id < cx->local_count; id++) {
        if (!cx->declared[id] || cx->reads[id] > 0) continue;
        InternedStr name = cx->names[id];
        if (!name || name[0] == '_') continue; // `_x` opts out, as in Rust

        char msg[160], help[192];
        if (cx->writes[id] == 0) {
            snprintf(msg, sizeof(msg), "unused variable: `%s`", name);
            snprintf(help, sizeof(help),
                     "if this is intentional, prefix it with an underscore: `_%s`", name);
            diag_lint(cx->diag, LINT_UNUSED_VARIABLES, cx->spans[id], msg, "", help);
        } else {
            snprintf(msg, sizeof(msg), "variable `%s` is assigned to, but never used", name);
            snprintf(help, sizeof(help), "consider using `_%s` instead", name);
            diag_lint(cx->diag, LINT_UNUSED_VARIABLES, cx->spans[id], msg, "", help);
        }
    }
}

static void check_missing_return(LintCtx *cx, bool body_completes) {
    const HirFunction *fn = cx->fn;
    if (!body_completes || !fn->return_type || fn->return_type->kind == HIR_TY_VOID) return;
    if (strcmp(fn->name, "main") == 0) return; // C99: `main` implicitly returns 0

    char label[192], note[192];
    const char *ty = fn->return_type->kind == HIR_TY_INT    ? "int"
                   : fn->return_type->kind == HIR_TY_CHAR   ? "char"
                   : fn->return_type->kind == HIR_TY_FLOAT  ? "float"
                   : fn->return_type->kind == HIR_TY_DOUBLE ? "double"
                   : fn->return_type->kind == HIR_TY_POINTER ? "pointer"
                   : "value";
    snprintf(label, sizeof(label), "expected `%s`, but control can reach the end of `%s`",
             ty, fn->name);
    snprintf(note, sizeof(note),
             "`%s` implicitly returns nothing on paths that have no `return` statement",
             fn->name);
    diag_emit_full(cx->diag, DIAG_ERROR, "E0308", fn->span, "mismatched types", label, note,
                   "add a `return` statement on every control-flow path");
}

void lint_check_module(const HirModule *mod, DiagEngine *diag) {
    int n = mod->function_count;
    // callee lists per function, for dead_code reachability from `main`
    InternedStr **calls = calloc((size_t)(n > 0 ? n : 1), sizeof(InternedStr *));
    int *call_counts = calloc((size_t)(n > 0 ? n : 1), sizeof(int));

    for (int i = 0; i < n; i++) {
        const HirFunction *fn = mod->functions[i];
        if (!fn->body) continue;

        uint32_t lc = fn->local_count;
        LintCtx cx = {
            .diag = diag,
            .fn = fn,
            .local_count = lc,
            .reads = calloc(lc + 1, sizeof(uint32_t)),
            .writes = calloc(lc + 1, sizeof(uint32_t)),
            .declared = calloc(lc + 1, sizeof(bool)),
            .names = calloc(lc + 1, sizeof(InternedStr)),
            .spans = calloc(lc + 1, sizeof(Span)),
            .frame_top = -1,
        };
        for (int p = 0; p < fn->param_count; p++) {
            uint32_t id = fn->params[p].local_id;
            if (id < lc) {
                cx.declared[id] = true;
                cx.names[id] = fn->params[p].name;
                cx.spans[id] = fn->params[p].span;
            }
        }

        bool completes = walk_stmt(&cx, fn->body, false, NULL);
        check_missing_return(&cx, completes);
        report_unused_locals(&cx);

        calls[i] = cx.callees;
        call_counts[i] = cx.callee_count;
        free(cx.reads);
        free(cx.writes);
        free(cx.declared);
        free(cx.names);
        free(cx.spans);
    }

    // dead_code: functions with bodies that `main` can never reach
    int main_idx = -1;
    for (int i = 0; i < n; i++) {
        if (mod->functions[i]->body && strcmp(mod->functions[i]->name, "main") == 0) main_idx = i;
    }
    if (main_idx >= 0) {
        bool *live = calloc((size_t)n, sizeof(bool));
        int *stack = calloc((size_t)n, sizeof(int));
        int top = 0;
        live[main_idx] = true;
        stack[top++] = main_idx;
        while (top > 0) {
            int f = stack[--top];
            for (int c = 0; c < call_counts[f]; c++) {
                for (int j = 0; j < n; j++) {
                    if (!live[j] && mod->functions[j]->body &&
                        mod->functions[j]->name == calls[f][c]) {
                        live[j] = true;
                        stack[top++] = j;
                    }
                }
            }
        }
        for (int i = 0; i < n; i++) {
            const HirFunction *fn = mod->functions[i];
            if (!fn->body || live[i] || fn->name[0] == '_') continue;
            char msg[160];
            snprintf(msg, sizeof(msg), "function `%s` is never used", fn->name);
            diag_lint(diag, LINT_DEAD_CODE, fn->span, msg, "", NULL);
        }
        free(live);
        free(stack);
    }

    for (int i = 0; i < n; i++) free(calls[i]);
    free(calls);
    free(call_counts);
}
