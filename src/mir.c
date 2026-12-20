#include "mir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// 1. CFG BUILDER HELPERS
// ============================================================================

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
    MirLocalId active_locals[256];
    int active_local_count;
    ControlTarget ctrl_stack[64];
    int ctrl_top;
} MirBuilder;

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

static MirOperand lower_expr_to_operand(MirBuilder *b, const HirExpr *expr);

static MirPlace lower_lvalue_to_place(MirBuilder *b, const HirExpr *expr) {
    if (expr->kind == HIR_EXPR_VAR) {
        return (MirPlace){ .local = expr->var.local_id, .deref = false, .field = NULL };
    }
    if (expr->kind == HIR_EXPR_DEREF) {
        MirOperand ptr_op = lower_expr_to_operand(b, expr->unary.operand);
        if (ptr_op.kind == MIR_OP_COPY && !ptr_op.place.deref && !ptr_op.place.field) {
            return (MirPlace){ .local = ptr_op.place.local, .deref = true, .field = NULL };
        }
        MirLocalId tmp = mir_new_temp(b, expr->unary.operand->type, expr->span);
        MirPlace lhs = { .local = tmp };
        mir_push_stmt(b, (MirStmt){
            .kind = MIR_STMT_ASSIGN,
            .span = expr->span,
            .assign = { .lhs = lhs, .rhs = { .kind = MIR_RV_USE, .use = ptr_op } }
        });
        return (MirPlace){ .local = tmp, .deref = true, .field = NULL };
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

// A zero constant of `ty` (float or int), for comparing an operand against zero
static MirOperand mir_zero_like(HirType *ty, HirType *int_ty) {
    if (ty && (ty->kind == HIR_TY_FLOAT || ty->kind == HIR_TY_DOUBLE)) {
        return (MirOperand){ .kind = MIR_OP_CONST_FLOAT, .type = ty, .float_val = 0.0 };
    }
    return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0 };
}

// Arguments that take ownership of a heap pointer: the named parameters only.
// Arguments passed through `...` (e.g. `printf("%p", p)`) are borrows.
static int call_owning_arg_count(MirRvalue rhs) {
    return rhs.call.has_varargs ? rhs.call.fixed_arg_count : rhs.call.arg_count;
}

static MirOperand lower_expr_to_operand(MirBuilder *b, const HirExpr *expr) {
    switch (expr->kind) {
        case HIR_EXPR_INT_LIT:
            return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = expr->int_val };
        case HIR_EXPR_FLOAT_LIT:
            return (MirOperand){ .kind = MIR_OP_CONST_FLOAT, .type = expr->type, .float_val = expr->float_val };
        case HIR_EXPR_STRING_LIT:
            return (MirOperand){ .kind = MIR_OP_CONST_STR, .type = expr->type, .str_val = expr->str_val };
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
                // Short-circuit: `a && b` only evaluates `b` when `a != 0`,
                // `a || b` only evaluates `b` when `a == 0`.
                bool is_and = expr->binary.op == TOKEN_AMP_AMP;
                MirLocalId tmp = mir_new_temp(b, expr->type, expr->span);
                MirPlace res = { .local = tmp };
                MirOperand lhs_op = lower_expr_to_operand(b, expr->binary.lhs);

                MirBlockId rhs_bb = mir_new_block(b);
                MirBlockId short_bb = mir_new_block(b);
                MirBlockId join_bb = mir_new_block(b);

                mir_terminate(b, (MirTerminator){
                    .kind = MIR_TERM_SWITCH_INT,
                    .span = expr->span,
                    .switch_int = {
                        .cond = lhs_op,
                        .then_bb = is_and ? rhs_bb : short_bb,
                        .else_bb = is_and ? short_bb : rhs_bb
                    }
                });

                // Short path: result is known from the lhs alone
                b->current_bb = short_bb;
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = expr->span,
                    .assign = {
                        .lhs = res,
                        .rhs = {
                            .kind = MIR_RV_USE,
                            .use = { .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = is_and ? 0 : 1 }
                        }
                    }
                });
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = expr->span, .goto_target = join_bb });

                // Long path: result is `rhs != 0`
                b->current_bb = rhs_bb;
                MirOperand rhs_op = lower_expr_to_operand(b, expr->binary.rhs);
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = expr->span,
                    .assign = {
                        .lhs = res,
                        .rhs = {
                            .kind = MIR_RV_BINARY,
                            .binary = {
                                .op = TOKEN_BANG_EQUAL,
                                .lhs = rhs_op,
                                .rhs = mir_zero_like(rhs_op.type, expr->type)
                            }
                        }
                    }
                });
                mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = expr->span, .goto_target = join_bb });

                b->current_bb = join_bb;
                return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = res };
            }

            MirOperand lhs_op = lower_expr_to_operand(b, expr->binary.lhs);
            MirOperand rhs_op = lower_expr_to_operand(b, expr->binary.rhs);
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
                HirType *op_ty = rhs_op.type;
                bool widen = expr->type && op_ty && expr->type->kind != op_ty->kind &&
                             (op_ty->kind == HIR_TY_INT || op_ty->kind == HIR_TY_FLOAT ||
                              op_ty->kind == HIR_TY_DOUBLE) &&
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
                    return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = target };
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
            } else {
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_ASSIGN,
                    .span = expr->span,
                    .assign = { .lhs = target, .rhs = { .kind = MIR_RV_USE, .use = rhs_op } }
                });
            }
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = target };
        }
        case HIR_EXPR_CALL: {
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
                            .func_name = expr->call.func_name,
                            .args = args,
                            .arg_count = expr->call.arg_count,
                            .fixed_arg_count = expr->call.fixed_arg_count,
                            .has_varargs = expr->call.has_varargs
                        }
                    }
                }
            });
            return (MirOperand){ .kind = MIR_OP_COPY, .type = expr->type, .place = lhs };
        }
    }
    return (MirOperand){ .kind = MIR_OP_CONST_INT, .type = expr->type, .int_val = 0 };
}

static void lower_stmt(MirBuilder *b, const HirStmt *stmt) {
    if (!stmt || mir_block_terminated(b, b->current_bb)) return;

    switch (stmt->kind) {
        case HIR_STMT_BLOCK: {
            int saved_active = b->active_local_count;
            for (int i = 0; i < stmt->block.stmt_count; i++) {
                lower_stmt(b, stmt->block.stmts[i]);
            }
            // Emit StorageDead in reverse declaration order (LIFO) when leaving block
            for (int i = b->active_local_count - 1; i >= saved_active; i--) {
                mir_push_stmt(b, (MirStmt){
                    .kind = MIR_STMT_STORAGE_DEAD,
                    .span = stmt->span,
                    .dead_local = b->active_locals[i]
                });
            }
            b->active_local_count = saved_active;
            break;
        }

        case HIR_STMT_LOCAL_DECL: {
            MirLocalId id = stmt->local_decl.local_id;
            b->body->locals[id].name = stmt->local_decl.name;
            b->body->locals[id].type = stmt->local_decl.type;
            b->body->locals[id].span = stmt->span;

            if (stmt->local_decl.init) {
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
            if (b->active_local_count < 256) {
                b->active_locals[b->active_local_count++] = id;
            }
            break;
        }

        case HIR_STMT_EXPR:
            (void)lower_expr_to_operand(b, stmt->expr_stmt.expr);
            break;

        case HIR_STMT_IF: {
            MirOperand cond = lower_expr_to_operand(b, stmt->if_stmt.cond);
            MirBlockId then_bb = mir_new_block(b);
            MirBlockId else_bb = mir_new_block(b);
            MirBlockId join_bb = mir_new_block(b);

            mir_terminate(b, (MirTerminator){
                .kind = MIR_TERM_SWITCH_INT,
                .span = stmt->span,
                .switch_int = { .cond = cond, .then_bb = then_bb, .else_bb = else_bb }
            });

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

            mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = cond_bb });

            // Condition header block
            b->current_bb = cond_bb;
            MirOperand cond = lower_expr_to_operand(b, stmt->while_stmt.cond);
            mir_terminate(b, (MirTerminator){
                .kind = MIR_TERM_SWITCH_INT,
                .span = stmt->span,
                .switch_int = { .cond = cond, .then_bb = body_bb, .else_bb = exit_bb }
            });

            // Push loop targets (`continue` jumps to `step_bb` so `for`-loop `i++` still runs!)
            if (b->ctrl_top + 1 < 64) {
                b->ctrl_stack[++b->ctrl_top] = (ControlTarget){
                    .break_bb = exit_bb,
                    .continue_bb = step_bb,
                    .active_local_depth = b->active_local_count
                };
            }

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
                if (hc.is_default) continue;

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
                        .else_bb = next_check_bb
                    }
                });

                b->current_bb = next_check_bb;
            }

            // Fallthrough of dispatch chain jumps to `default:` (or `exit_bb` if no default)
            mir_terminate(b, (MirTerminator){ .kind = MIR_TERM_GOTO, .span = stmt->span, .goto_target = default_bb });

            // Push `switch` target (`break` exits switch; `continue` targets enclosing loop)
            if (b->ctrl_top + 1 < 64) {
                b->ctrl_stack[++b->ctrl_top] = (ControlTarget){
                    .break_bb = exit_bb,
                    .continue_bb = UINT32_MAX,
                    .active_local_depth = b->active_local_count
                };
            }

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
                if (val.kind == MIR_OP_COPY && (val.place.deref || val.place.field)) {
                    MirPlace tmp = { .local = mir_new_temp(b, val.type, stmt->span) };
                    mir_push_stmt(b, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = stmt->span,
                        .assign = { .lhs = tmp, .rhs = { .kind = MIR_RV_USE, .use = val } }
                    });
                    val = (MirOperand){ .kind = MIR_OP_COPY, .type = val.type, .place = tmp };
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

MirModule *mir_lower_hir(const HirModule *hir, Arena *mir_arena,
                         StringInterner *interner, DiagEngine *diag) {
    (void)diag;
    MirModule *mod = ARENA_NEW(mir_arena, MirModule);
    mod->body_count = hir->function_count;
    if (hir->function_count > 0) {
        mod->bodies = ARENA_ARRAY(mir_arena, MirBody *, (size_t)hir->function_count);
    }

    for (int i = 0; i < hir->function_count; i++) {
        const HirFunction *fn = hir->functions[i];
        MirBody *body = ARENA_NEW(mir_arena, MirBody);
        body->name = fn->name;
        body->return_type = fn->return_type;
        body->param_count = fn->param_count;
        body->is_variadic = fn->is_variadic;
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
            .ctrl_top = -1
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

        mod->bodies[i] = body;
    }

    return mod;
}

// ============================================================================
// 3. RUST-STYLE DATAFLOW BORROW & SAFETY CHECKER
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
    PROV_HEAP           // Returned by `malloc()`
} PtrProvenance;

typedef struct {
    LocalState state;
    PtrProvenance prov;
    MirLocalId target_local; // If prov == PROV_LOCAL_STACK, which local it borrows
    Span move_span;          // Exact source location where ownership was moved
} SlotInfo;

static SlotInfo join_slot(SlotInfo a, SlotInfo b) {
    if (a.state == STATE_BOTTOM) return b;
    if (b.state == STATE_BOTTOM) return a;

    SlotInfo out = a;
    if (a.move_span.file == NULL && b.move_span.file != NULL) {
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
    if (a.prov != b.prov) {
        out.prov = (a.prov == PROV_LOCAL_STACK || b.prov == PROV_LOCAL_STACK)
                       ? PROV_LOCAL_STACK
                       : PROV_UNKNOWN;
    }
    return out;
}

static void check_place_read(const MirBody *body, const SlotInfo *slots,
                             MirPlace place, Span span, DiagEngine *diag,
                             bool *reported) {
    MirLocalId id = place.local;
    if (id >= body->local_count || reported[id]) return;

    SlotInfo info = slots[id];
    const MirLocalDecl *decl = &body->locals[id];

    if (info.state == STATE_UNINIT || info.state == STATE_MAYBE_UNINIT) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 info.state == STATE_UNINIT
                     ? "use of possibly-uninitialized variable `%s`"
                     : "use of variable `%s` which is uninitialized on some control-flow paths",
                 decl->name);
        diag_emit(diag, DIAG_ERROR, span, msg, "used here before initialization");
        reported[id] = true;
    } else if (info.state == STATE_MOVED || info.state == STATE_MAYBE_MOVED) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 info.state == STATE_MOVED
                     ? "use of moved pointer `%s`"
                     : "use of pointer `%s` which may have been moved on another branch",
                 decl->name);
        diag_emit(diag, DIAG_ERROR, span, msg,
                  place.deref ? "dereferenced after move" : "value used here after move");
        if (info.move_span.file != NULL) {
            diag_emit(diag, DIAG_NOTE, info.move_span,
                      "value moved here", "ownership transferred here");
        }
        reported[id] = true;
    } else if (info.state == STATE_FREED || info.state == STATE_MAYBE_FREED) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 info.state == STATE_FREED
                     ? "use of freed pointer `%s` (use-after-free)"
                     : "use of pointer `%s` which may already be freed on another branch",
                 decl->name);
        diag_emit(diag, DIAG_ERROR, span, msg,
                  place.deref ? "dereferenced after `free()`" : "read after `free()`");
        reported[id] = true;
    } else if (info.state == STATE_DANGLING || info.state == STATE_MAYBE_DANGLING) {
        char msg[256], label[160];
        const char *target = body->locals[info.target_local].name;
        snprintf(msg, sizeof(msg),
                 info.state == STATE_DANGLING
                     ? "use of dangling pointer `%s`: `%s` is no longer in scope"
                     : "use of pointer `%s` which may dangle: `%s` is out of scope on some paths",
                 decl->name, target);
        snprintf(label, sizeof(label), "%s after `%s` went out of scope",
                 place.deref ? "dereferenced" : "read", target);
        diag_emit(diag, DIAG_ERROR, span, msg, label);
        reported[id] = true;
    }
}

static void check_operand_read(const MirBody *body, const SlotInfo *slots,
                               MirOperand op, Span span, DiagEngine *diag,
                               bool *reported) {
    if (op.kind == MIR_OP_COPY) {
        check_place_read(body, slots, op.place, span, diag, reported);
    }
}

static void transfer_stmt(const MirBody *body, SlotInfo *slots, const MirStmt *stmt,
                          DiagEngine *diag, bool *reported, bool emit_errors) {
    if (stmt->kind == MIR_STMT_STORAGE_DEAD) {
        MirLocalId dead = stmt->dead_local;
        // Invalidate any pointer borrowing this dying stack local!
        for (uint32_t i = 0; i < body->local_count; i++) {
            if (slots[i].prov == PROV_LOCAL_STACK && slots[i].target_local == dead) {
                slots[i].state = STATE_DANGLING;
            }
        }
        return;
    }

    if (stmt->kind != MIR_STMT_ASSIGN) return;

    MirPlace lhs = stmt->assign.lhs;
    MirRvalue rhs = stmt->assign.rhs;

    // If writing through a dereference `*ptr = val`, `ptr` itself is being read/dereferenced!
    if (lhs.deref && emit_errors) {
        check_place_read(body, slots, lhs, stmt->span, diag, reported);
    }

    // Check operands read on the RHS
    if (emit_errors) {
        switch (rhs.kind) {
            case MIR_RV_USE:
                check_operand_read(body, slots, rhs.use, stmt->span, diag, reported);
                break;
            case MIR_RV_REF:
                if (rhs.ref_place.deref) {
                    check_place_read(body, slots, rhs.ref_place, stmt->span, diag, reported);
                }
                break;
            case MIR_RV_UNARY:
                check_operand_read(body, slots, rhs.unary.operand, stmt->span, diag, reported);
                break;
            case MIR_RV_CAST:
                check_operand_read(body, slots, rhs.cast_from, stmt->span, diag, reported);
                break;
            case MIR_RV_VA_START:
            case MIR_RV_VA_ARG:
                check_operand_read(body, slots, rhs.va_ap, stmt->span, diag, reported);
                break;
            case MIR_RV_BINARY:
                check_operand_read(body, slots, rhs.binary.lhs, stmt->span, diag, reported);
                check_operand_read(body, slots, rhs.binary.rhs, stmt->span, diag, reported);
                break;
            case MIR_RV_CALL:
                for (int a = 0; a < rhs.call.arg_count; a++) {
                    // `free(p)` on a freed `p` is reported below as a double free
                    if (a == 0 && strcmp(rhs.call.func_name, "free") == 0 &&
                        rhs.call.args[0].kind == MIR_OP_COPY && !rhs.call.args[0].place.deref &&
                        (slots[rhs.call.args[0].place.local].state == STATE_FREED ||
                         slots[rhs.call.args[0].place.local].state == STATE_MAYBE_FREED)) {
                        continue;
                    }
                    check_operand_read(body, slots, rhs.call.args[a], stmt->span, diag, reported);
                }
                break;
        }
    }

    // Catch storing a stack-local borrow into an outliving pointer parameter (`*out_ptr = &local`)
    if (lhs.deref && body->locals[lhs.local].is_param && rhs.kind == MIR_RV_USE &&
        rhs.use.kind == MIR_OP_COPY) {
        SlotInfo src = slots[rhs.use.place.local];
        if (src.prov == PROV_LOCAL_STACK && emit_errors) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "dangling pointer: cannot store address of stack variable `%s` into outliving pointer `%s`",
                     body->locals[src.target_local].name, body->locals[lhs.local].name);
            diag_emit(diag, DIAG_ERROR, stmt->span, msg,
                      "borrowed local does not live long enough");
        }
    }

    // Handle `free(ptr)` ownership transition & double-free detection
    if (rhs.kind == MIR_RV_CALL && strcmp(rhs.call.func_name, "free") == 0 &&
        rhs.call.arg_count >= 1 && rhs.call.args[0].kind == MIR_OP_COPY) {
        MirLocalId arg_id = rhs.call.args[0].place.local;
        if (emit_errors && !reported[arg_id] &&
            (slots[arg_id].state == STATE_FREED || slots[arg_id].state == STATE_MAYBE_FREED)) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "double free of pointer `%s` (value already freed)",
                     body->locals[arg_id].name);
            diag_emit(diag, DIAG_ERROR, stmt->span, msg, "freed a second time here");
            reported[arg_id] = true;
        }
        slots[arg_id].state = STATE_FREED;
    }

    // Record ownership moves when passing a heap pointer to a non-free function
    if (rhs.kind == MIR_RV_CALL && strcmp(rhs.call.func_name, "free") != 0) {
        for (int a = 0; a < call_owning_arg_count(rhs); a++) {
            if (rhs.call.args[a].kind == MIR_OP_COPY &&
                !rhs.call.args[a].place.deref && !rhs.call.args[a].place.field) {
                MirLocalId arg_id = rhs.call.args[a].place.local;
                if (slots[arg_id].prov == PROV_HEAP) {
                    slots[arg_id].state = STATE_MOVED;
                    slots[arg_id].prov = PROV_UNKNOWN;
                    slots[arg_id].move_span = stmt->span;
                }
            }
        }
    }

    // Storing an owned heap pointer through `*p` or into a field moves ownership there
    if ((lhs.deref || lhs.field) && rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
        !rhs.use.place.deref && !rhs.use.place.field) {
        MirLocalId src_id = rhs.use.place.local;
        if (slots[src_id].prov == PROV_HEAP) {
            slots[src_id].state = STATE_MOVED;
            slots[src_id].prov = PROV_UNKNOWN;
            slots[src_id].move_span = stmt->span;
        }
    }

    // Update destination slot state when assigning directly to a local (`local = ...`)
    if (!lhs.deref && !lhs.field) {
        MirLocalId dst = lhs.local;
        memset(&slots[dst], 0, sizeof(SlotInfo));
        slots[dst].state = STATE_INIT;

        if (rhs.kind == MIR_RV_REF && !rhs.ref_place.deref) {
            MirLocalId borrowed = rhs.ref_place.local;
            if (!body->locals[borrowed].is_param) {
                slots[dst].prov = PROV_LOCAL_STACK;
                slots[dst].target_local = borrowed;
            }
        } else if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
                   !rhs.use.place.deref && !rhs.use.place.field) {
            MirLocalId src_id = rhs.use.place.local;
            SlotInfo src_info = slots[src_id];
            slots[dst] = src_info;

            if (src_info.prov == PROV_HEAP && src_id != dst) {
                slots[src_id].state = STATE_MOVED; // Ownership moved to `dst`!
                slots[src_id].prov = PROV_UNKNOWN;
                slots[src_id].move_span = stmt->span;
            }
        } else if (rhs.kind == MIR_RV_CALL &&
                   (strcmp(rhs.call.func_name, "malloc") == 0 ||
                    strcmp(rhs.call.func_name, "calloc") == 0)) {
            slots[dst].prov = PROV_HEAP;
        }
    }
}

static void check_terminator(const MirBody *body, const SlotInfo *slots,
                             const MirTerminator *term, DiagEngine *diag,
                             bool *reported) {
    if (term->kind == MIR_TERM_SWITCH_INT) {
        check_operand_read(body, slots, term->switch_int.cond, term->span, diag, reported);
    } else if (term->kind == MIR_TERM_RETURN && term->has_return_val) {
        MirOperand rv = term->return_val;
        bool returns_local_ptr = rv.kind == MIR_OP_COPY && !rv.place.deref && !rv.place.field &&
                                 slots[rv.place.local].prov == PROV_LOCAL_STACK;
        if (!returns_local_ptr) {
            check_operand_read(body, slots, rv, term->span, diag, reported);
        }

        // Reject returning a pointer to a local stack variable (`return &local;`)!
        if (returns_local_ptr) {
            MirLocalId ret_id = rv.place.local;
            SlotInfo info = slots[ret_id];
            {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "cannot return reference to local variable `%s` (dangling stack pointer)",
                         body->locals[info.target_local].name);
                diag_emit(diag, DIAG_ERROR, term->span, msg,
                          "returns a pointer to data owned by the current function");
            }
        }
    }
}

static void mir_check_body(const MirBody *body, DiagEngine *diag) {
    uint32_t n_blocks = body->block_count;
    uint32_t n_locals = body->local_count;
    if (n_blocks == 0 || n_locals == 0) return;

    SlotInfo (*in_state)[n_locals]  = calloc(n_blocks, sizeof(*in_state));
    SlotInfo (*out_state)[n_locals] = calloc(n_blocks, sizeof(*out_state));
    bool *reported = calloc(n_locals, sizeof(bool));

    // Entry block `bb0` starts with parameters and aggregate arrays/structs INIT, scalars UNINIT
    for (uint32_t l = 0; l < n_locals; l++) {
        HirType *ty = body->locals[l].type;
        bool is_aggregate = ty && (ty->kind == HIR_TY_ARRAY || ty->kind == HIR_TY_STRUCT);
        in_state[0][l].state = (body->locals[l].is_param || is_aggregate) ? STATE_INIT : STATE_UNINIT;
    }

    // Iterate forward dataflow until fixed point across all loops & branches
    bool changed = true;
    while (changed) {
        changed = false;

        for (uint32_t b = 0; b < n_blocks; b++) {
            SlotInfo cur[n_locals];
            memcpy(cur, in_state[b], sizeof(cur));

            const MirBasicBlock *bb = &body->blocks[b];
            for (int s = 0; s < bb->stmt_count; s++) {
                transfer_stmt(body, cur, &bb->stmts[s], diag, reported, false);
            }

            if (memcmp(cur, out_state[b], sizeof(cur)) != 0) {
                memcpy(out_state[b], cur, sizeof(cur));
                changed = true;
            }

            // Propagate out_state[b] into successor blocks
            MirBlockId succs[2];
            int succ_count = 0;
            if (bb->terminator.kind == MIR_TERM_GOTO) {
                succs[succ_count++] = bb->terminator.goto_target;
            } else if (bb->terminator.kind == MIR_TERM_SWITCH_INT) {
                succs[succ_count++] = bb->terminator.switch_int.then_bb;
                succs[succ_count++] = bb->terminator.switch_int.else_bb;
            }

            for (int k = 0; k < succ_count; k++) {
                MirBlockId dst = succs[k];
                bool dst_changed = false;
                for (uint32_t l = 0; l < n_locals; l++) {
                    SlotInfo joined = join_slot(in_state[dst][l], out_state[b][l]);
                    if (memcmp(&joined, &in_state[dst][l], sizeof(SlotInfo)) != 0) {
                        in_state[dst][l] = joined;
                        dst_changed = true;
                    }
                }
                if (dst_changed) changed = true;
            }
        }
    }

    // Final diagnostic pass using converged fixed-point states
    for (uint32_t b = 0; b < n_blocks; b++) {
        SlotInfo cur[n_locals];
        memcpy(cur, in_state[b], sizeof(cur));

        const MirBasicBlock *bb = &body->blocks[b];
        for (int s = 0; s < bb->stmt_count; s++) {
            transfer_stmt(body, cur, &bb->stmts[s], diag, reported, true);
        }
        check_terminator(body, cur, &bb->terminator, diag, reported);
    }

    free(in_state);
    free(out_state);
    free(reported);
}

void mir_check_safety(const MirModule *mir, DiagEngine *diag) {
    for (int i = 0; i < mir->body_count; i++) {
        mir_check_body(mir->bodies[i], diag);
    }
}

// ============================================================================
// 4. MIR CFG PRETTY-PRINTER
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
        case MIR_OP_CONST_FLOAT: printf("%g", op.float_val); break;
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
                        printf("%s(", rv.call.func_name);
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
// 5. DROP ELABORATION (Rust-Style Automatic `free()` Insertion in MIR)
// ============================================================================

typedef enum {
    OWN_NONE = 0,     // Non-owning value (int, stack borrow, parameter)
    OWN_LIVE,         // Owns a live heap allocation from malloc()
    OWN_MOVED,        // Ownership transferred to another variable, callee, or return
    OWN_FREED,        // Explicitly freed via free()
    OWN_MAYBE         // Live on some paths, moved/freed on others (needs drop flag!)
} OwnershipState;

static OwnershipState join_ownership(OwnershipState a, OwnershipState b) {
    if (a == OWN_NONE) return b;
    if (b == OWN_NONE) return a;
    if (a == b) return a;
    return OWN_MAYBE;
}

static bool is_malloc_call(MirRvalue rhs) {
    return rhs.kind == MIR_RV_CALL &&
           (strcmp(rhs.call.func_name, "malloc") == 0 ||
            strcmp(rhs.call.func_name, "calloc") == 0);
}

static bool is_free_call(MirRvalue rhs) {
    return rhs.kind == MIR_RV_CALL && strcmp(rhs.call.func_name, "free") == 0;
}

static void drop_transfer_stmt(uint32_t max_locals, OwnershipState *own, MirStmt stmt) {
    if (stmt.kind != MIR_STMT_ASSIGN) return;

    MirPlace lhs = stmt.assign.lhs;
    MirRvalue rhs = stmt.assign.rhs;

    // 1. Manual `free(ptr)` marks ptr as OWN_FREED
    if (is_free_call(rhs) && rhs.call.arg_count >= 1 && rhs.call.args[0].kind == MIR_OP_COPY) {
        MirLocalId arg = rhs.call.args[0].place.local;
        if (arg < max_locals && (own[arg] == OWN_LIVE || own[arg] == OWN_MAYBE)) {
            own[arg] = OWN_FREED;
        }
    }

    // 2. Passing an owned heap pointer to another function moves ownership
    if (rhs.kind == MIR_RV_CALL && !is_free_call(rhs)) {
        for (int i = 0; i < call_owning_arg_count(rhs); i++) {
            if (rhs.call.args[i].kind == MIR_OP_COPY &&
                !rhs.call.args[i].place.deref && !rhs.call.args[i].place.field) {
                MirLocalId arg = rhs.call.args[i].place.local;
                if (arg < max_locals && (own[arg] == OWN_LIVE || own[arg] == OWN_MAYBE)) {
                    own[arg] = OWN_MOVED;
                }
            }
        }
    }

    // 3. Storing an owned pointer through `*p` or into a field moves ownership out
    if ((lhs.deref || lhs.field) && rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
        !rhs.use.place.deref && !rhs.use.place.field) {
        MirLocalId src = rhs.use.place.local;
        if (src < max_locals && (own[src] == OWN_LIVE || own[src] == OWN_MAYBE)) {
            own[src] = OWN_MOVED;
        }
    }

    // 4. Direct assignment to a local variable (`dst = ...`)
    if (!lhs.deref && !lhs.field && lhs.local < max_locals) {
        MirLocalId dst = lhs.local;
        if (is_malloc_call(rhs)) {
            own[dst] = OWN_LIVE;
        } else if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
                   !rhs.use.place.deref && !rhs.use.place.field) {
            MirLocalId src = rhs.use.place.local;
            if (src < max_locals && (own[src] == OWN_LIVE || own[src] == OWN_MAYBE)) {
                own[dst] = own[src];
                own[src] = OWN_MOVED;
            } else {
                own[dst] = OWN_NONE;
            }
        } else {
            own[dst] = OWN_NONE;
        }
    }
}

static MirStmt make_free_call_stmt(MirBuilder *b, MirLocalId target_local, Span span) {
    HirType *void_ty = ARENA_NEW(b->arena, HirType);
    void_ty->kind = HIR_TY_VOID;

    MirLocalId tmp = mir_new_temp(b, void_ty, span);
    MirOperand *args = ARENA_ARRAY(b->arena, MirOperand, 1);
    args[0] = (MirOperand){
        .kind = MIR_OP_COPY,
        .type = b->body->locals[target_local].type,
        .place = { .local = target_local, .deref = false, .field = NULL }
    };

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
                    .arg_count = 1
                }
            }
        }
    };
}

static void elaborate_drops_body(MirBody *body, Arena *arena, StringInterner *interner) {
    uint32_t orig_blocks = body->block_count;
    uint32_t n_locals = body->local_count;
    if (orig_blocks == 0 || n_locals == 0) return;

    OwnershipState (*in_own)[n_locals]  = calloc(orig_blocks, sizeof(*in_own));
    OwnershipState (*out_own)[n_locals] = calloc(orig_blocks, sizeof(*out_own));

    // Step 1: Forward dataflow to compute ownership state at every basic block
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t b = 0; b < orig_blocks; b++) {
            OwnershipState cur[n_locals];
            memcpy(cur, in_own[b], sizeof(cur));

            const MirBasicBlock *bb = &body->blocks[b];
            for (int s = 0; s < bb->stmt_count; s++) {
                drop_transfer_stmt(n_locals, cur, bb->stmts[s]);
            }

            if (memcmp(cur, out_own[b], sizeof(cur)) != 0) {
                memcpy(out_own[b], cur, sizeof(cur));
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
                for (uint32_t l = 0; l < n_locals; l++) {
                    OwnershipState joined = join_ownership(in_own[dst][l], out_own[b][l]);
                    if (joined != in_own[dst][l]) {
                        in_own[dst][l] = joined;
                        changed = true;
                    }
                }
            }
        }
    }

    // Step 2: Allocate boolean drop flags for any local that reaches OWN_MAYBE at StorageDead
    MirLocalId *drop_flags = malloc(sizeof(MirLocalId) * n_locals);
    for (uint32_t l = 0; l < n_locals; l++) drop_flags[l] = UINT32_MAX;

    MirBuilder builder = {
        .arena = arena,
        .interner = interner,
        .body = body,
        .current_bb = 0
    };

    HirType *int_ty = ARENA_NEW(arena, HirType);
    int_ty->kind = HIR_TY_INT;
    int_ty->size = 4;
    int_ty->align = 4;

    for (uint32_t b = 0; b < orig_blocks; b++) {
        OwnershipState cur[n_locals];
        memcpy(cur, in_own[b], sizeof(cur));
        const MirBasicBlock *bb = &body->blocks[b];
        for (int s = 0; s < bb->stmt_count; s++) {
            MirStmt st = bb->stmts[s];
            if (st.kind == MIR_STMT_STORAGE_DEAD && cur[st.dead_local] == OWN_MAYBE) {
                if (drop_flags[st.dead_local] == UINT32_MAX) {
                    drop_flags[st.dead_local] = mir_new_temp(&builder, int_ty, st.span);
                }
            }
            drop_transfer_stmt(n_locals, cur, st);
        }
    }

    // Step 3: Rewrite statements in each original block to maintain drop flags & inject free()
    for (uint32_t b = 0; b < orig_blocks; b++) {
        OwnershipState cur[n_locals];
        memcpy(cur, in_own[b], sizeof(cur));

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


        // Reset block statements so we can rebuild them cleanly
        bb->stmt_count = 0;
        bb->terminator.kind = MIR_TERM_NONE;
        builder.current_bb = b;

        // Initialize drop flags to 0 in entry block bb0
        if (b == 0) {
            for (uint32_t l = 0; l < n_locals; l++) {
                if (drop_flags[l] != UINT32_MAX) {
                    mir_push_stmt(&builder, (MirStmt){
                        .kind = MIR_STMT_ASSIGN,
                        .span = body->span,
                        .assign = {
                            .lhs = { .local = drop_flags[l] },
                            .rhs = {
                                .kind = MIR_RV_USE,
                                .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0 }
                            }
                        }
                    });
                }
            }
        }

        for (int s = 0; s < old_count; s++) {
            MirStmt st = old_stmts[s];

            if (st.kind == MIR_STMT_ASSIGN) {
                MirPlace lhs = st.assign.lhs;
                MirRvalue rhs = st.assign.rhs;

                // Update drop flags when a tracked local is allocated, moved, or manually freed
                if (is_free_call(rhs) && rhs.call.arg_count >= 1 && rhs.call.args[0].kind == MIR_OP_COPY) {
                    MirLocalId arg = rhs.call.args[0].place.local;
                    if (arg < n_locals && drop_flags[arg] != UINT32_MAX) {
                        mir_push_stmt(&builder, (MirStmt){
                            .kind = MIR_STMT_ASSIGN,
                            .span = st.span,
                            .assign = {
                                .lhs = { .local = drop_flags[arg] },
                                .rhs = { .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0 } }
                            }
                        });
                    }
                }
                if (rhs.kind == MIR_RV_CALL && !is_free_call(rhs)) {
                    for (int i = 0; i < call_owning_arg_count(rhs); i++) {
                        if (rhs.call.args[i].kind == MIR_OP_COPY &&
                            !rhs.call.args[i].place.deref && !rhs.call.args[i].place.field) {
                            MirLocalId arg = rhs.call.args[i].place.local;
                            if (arg < n_locals && drop_flags[arg] != UINT32_MAX) {
                                mir_push_stmt(&builder, (MirStmt){
                                    .kind = MIR_STMT_ASSIGN,
                                    .span = st.span,
                                    .assign = {
                                        .lhs = { .local = drop_flags[arg] },
                                        .rhs = { .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0 } }
                                    }
                                });
                            }
                        }
                    }
                }
                if ((lhs.deref || lhs.field) && rhs.kind == MIR_RV_USE &&
                    rhs.use.kind == MIR_OP_COPY && !rhs.use.place.deref && !rhs.use.place.field) {
                    MirLocalId src = rhs.use.place.local;
                    if (src < n_locals && drop_flags[src] != UINT32_MAX) {
                        mir_push_stmt(&builder, (MirStmt){
                            .kind = MIR_STMT_ASSIGN,
                            .span = st.span,
                            .assign = {
                                .lhs = { .local = drop_flags[src] },
                                .rhs = { .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0 } }
                            }
                        });
                    }
                }
                if (!lhs.deref && !lhs.field && lhs.local < n_locals) {
                    if (is_malloc_call(rhs) && drop_flags[lhs.local] != UINT32_MAX) {
                        mir_push_stmt(&builder, (MirStmt){
                            .kind = MIR_STMT_ASSIGN,
                            .span = st.span,
                            .assign = {
                                .lhs = { .local = drop_flags[lhs.local] },
                                .rhs = { .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 1 } }
                            }
                        });
                    } else if (rhs.kind == MIR_RV_USE && rhs.use.kind == MIR_OP_COPY &&
                               !rhs.use.place.deref && !rhs.use.place.field) {
                        MirLocalId src = rhs.use.place.local;
                        if (src < n_locals && drop_flags[src] != UINT32_MAX) {
                            mir_push_stmt(&builder, (MirStmt){
                                .kind = MIR_STMT_ASSIGN,
                                .span = st.span,
                                .assign = {
                                    .lhs = { .local = drop_flags[src] },
                                    .rhs = { .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 0 } }
                                }
                            });
                        }
                        if (drop_flags[lhs.local] != UINT32_MAX &&
                            (cur[src] == OWN_LIVE || cur[src] == OWN_MAYBE)) {
                            mir_push_stmt(&builder, (MirStmt){
                                .kind = MIR_STMT_ASSIGN,
                                .span = st.span,
                                .assign = {
                                    .lhs = { .local = drop_flags[lhs.local] },
                                    .rhs = { .kind = MIR_RV_USE, .use = { .kind = MIR_OP_CONST_INT, .type = int_ty, .int_val = 1 } }
                                }
                            });
                        }
                    }
                }

                mir_push_stmt(&builder, st);
                drop_transfer_stmt(n_locals, cur, st);
            } else if (st.kind == MIR_STMT_STORAGE_DEAD) {
                MirLocalId dead = st.dead_local;
                if (dead < n_locals && cur[dead] == OWN_LIVE) {
                    // Unconditional Rust-style Drop: insert `free(dead)` right before StorageDead!
                    mir_push_stmt(&builder, make_free_call_stmt(&builder, dead, st.span));
                } else if (dead < n_locals && cur[dead] == OWN_MAYBE && drop_flags[dead] != UINT32_MAX) {
                    // Conditional Drop via drop flag: split block into `if (_drop_flag) free(dead);`
                    MirBlockId drop_bb = mir_new_block(&builder);
                    MirBlockId cont_bb = mir_new_block(&builder);

                    mir_terminate(&builder, (MirTerminator){
                        .kind = MIR_TERM_SWITCH_INT,
                        .span = st.span,
                        .switch_int = {
                            .cond = {
                                .kind = MIR_OP_COPY,
                                .type = int_ty,
                                .place = { .local = drop_flags[dead] }
                            },
                            .then_bb = drop_bb,
                            .else_bb = cont_bb
                        }
                    });

                    builder.current_bb = drop_bb;
                    mir_push_stmt(&builder, make_free_call_stmt(&builder, dead, st.span));
                    mir_terminate(&builder, (MirTerminator){
                        .kind = MIR_TERM_GOTO,
                        .span = st.span,
                        .goto_target = cont_bb
                    });

                    builder.current_bb = cont_bb;
                }
                mir_push_stmt(&builder, st);
            }
        }

        mir_terminate(&builder, old_term);
    }

    free(in_own);
    free(out_own);
    free(drop_flags);
}

void mir_elaborate_drops(MirModule *mir, Arena *mir_arena, StringInterner *interner) {
    for (int i = 0; i < mir->body_count; i++) {
        elaborate_drops_body(mir->bodies[i], mir_arena, interner);
    }
}
