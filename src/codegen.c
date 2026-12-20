#include "codegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// System V AMD64 integer/pointer argument registers
static const char *ARG_REGS_64[6] = { "%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9" };
static const char *ARG_REGS_32[6] = { "%edi", "%esi", "%edx", "%ecx", "%r8d", "%r9d" };

// A cold-path panic stub, emitted after the function epilogue
typedef struct {
    int id;
    char *message;        // Full `dprintf` format, already escaped for `.string`
} PanicStub;

typedef struct {
    FILE *out;
    const MirBody *body;
    int *local_offsets;   // Negative byte offset from %rbp for each MirLocalId
    int frame_size;       // 16-byte aligned stack frame size
    int string_lit_count;
    const CodegenOptions *opts;
    int panic_count;      // Module-wide, so stub labels are unique
    PanicStub *stubs;     // Pending stubs for the current function
    int stub_count;
    int stub_cap;
} CodegenCtx;

// Appends `text` to `buf`, escaping it for a GNU as `.string` that is also a printf format
static void append_escaped(char *buf, size_t cap, const char *text, bool printf_escape) {
    size_t len = strlen(buf);
    for (const char *p = text; *p && len + 4 < cap; p++) {
        if (*p == '"' || *p == '\\') buf[len++] = '\\';
        if (*p == '%' && printf_escape) buf[len++] = '%';
        if (*p == '\n') { buf[len++] = '\\'; buf[len++] = 'n'; continue; }
        buf[len++] = *p;
    }
    buf[len] = '\0';
}

// Emits `jcc .L_panic_N` and records a stub that prints rustc's panic message:
//   thread 'main' panicked at file.c:LINE:COL:
//   <what>
// `what` may contain `%lld`, which receives the value left in %rax (the bad index).
static void emit_panic_branch(CodegenCtx *cg, const char *jcc, Span span, const char *what) {
    int id = cg->panic_count++;
    fprintf(cg->out, "    %s .L_panic_%d\n", jcc, id);

    char msg[512] = "thread 'main' panicked at ";
    append_escaped(msg, sizeof(msg), span.file ? span.file : "<unknown>", true);
    char loc[64];
    int col = cg->opts && cg->opts->diag ? diag_column(cg->opts->diag, span) : 1;
    snprintf(loc, sizeof(loc), ":%d:%d:\n", span.line, col);
    append_escaped(msg, sizeof(msg), loc, false);
    append_escaped(msg, sizeof(msg), what, false);
    append_escaped(msg, sizeof(msg), "\n", false);

    if (cg->stub_count == cg->stub_cap) {
        cg->stub_cap = cg->stub_cap ? cg->stub_cap * 2 : 8;
        cg->stubs = realloc(cg->stubs, sizeof(PanicStub) * (size_t)cg->stub_cap);
    }
    cg->stubs[cg->stub_count].id = id;
    size_t mlen = strlen(msg) + 1;
    cg->stubs[cg->stub_count].message = malloc(mlen);
    memcpy(cg->stubs[cg->stub_count].message, msg, mlen);
    cg->stub_count++;
}

// `jne` to a panic unless %rax holds a value representable as a 32-bit `int`
static void emit_i32_overflow_check(CodegenCtx *cg, Span span, const char *what) {
    fprintf(cg->out, "    movslq %%eax, %%rdx\n");
    fprintf(cg->out, "    cmpq %%rdx, %%rax\n");
    emit_panic_branch(cg, "jne", span, what);
}

static void emit_panic_stubs(CodegenCtx *cg) {
    for (int i = 0; i < cg->stub_count; i++) {
        PanicStub *st = &cg->stubs[i];
        fprintf(cg->out, "    .section .rodata\n");
        fprintf(cg->out, ".L_panic_msg_%d:\n", st->id);
        fprintf(cg->out, "    .string \"%s\"\n", st->message);
        fprintf(cg->out, "    .text\n");
        fprintf(cg->out, ".L_panic_%d:\n", st->id);
        // Never returns, so callee-saved %rbx can hold the offending value (for `%%lld`)
        fprintf(cg->out, "    movq %%rax, %%rbx\n");
        fprintf(cg->out, "    andq $-16, %%rsp\n");
        fprintf(cg->out, "    xorl %%edi, %%edi\n");          // fflush(NULL): earlier output first
        fprintf(cg->out, "    call fflush@PLT\n");
        fprintf(cg->out, "    movq %%rbx, %%rdx\n");
        fprintf(cg->out, "    leaq .L_panic_msg_%d(%%rip), %%rsi\n", st->id);
        fprintf(cg->out, "    movl $2, %%edi\n");             // stderr
        fprintf(cg->out, "    xorl %%eax, %%eax\n");
        fprintf(cg->out, "    call dprintf@PLT\n");
        fprintf(cg->out, "    movl $101, %%edi\n");           // Rust's panic exit status
        fprintf(cg->out, "    call exit@PLT\n");
        free(st->message);
    }
    cg->stub_count = 0;
}

static bool is_int_like_ty(const HirType *t) {
    return t && (t->kind == HIR_TY_INT || t->kind == HIR_TY_CHAR);
}

static size_t align_up_16(size_t n) {
    return (n + 15) & ~((size_t)15);
}

// Computes the effective memory address of `place` into `%rcx`
static void emit_place_addr(CodegenCtx *cg, MirPlace place) {
    int offset = cg->local_offsets[place.local];
    if (place.deref) {
        // Load pointer stored in local slot into %rcx
        fprintf(cg->out, "    movq %d(%%rbp), %%rcx\n", offset);
    } else {
        // Address of the local slot itself on the stack
        fprintf(cg->out, "    leaq %d(%%rbp), %%rcx\n", offset);
    }

    if (place.field && place.field->offset > 0) {
        fprintf(cg->out, "    addq $%zu, %%rcx\n", place.field->offset);
    }
}

// Loads the value of `place` (sign-extending 32-bit int/char to 64-bit %rax)
static void emit_load_place(CodegenCtx *cg, MirPlace place, const HirType *ty) {
    emit_place_addr(cg, place);
    if (ty && ty->kind == HIR_TY_ARRAY) {
        // Array-to-pointer decay: value of an array expression is its base address
        fprintf(cg->out, "    movq %%rcx, %%rax\n");
    } else if (ty && ty->kind == HIR_TY_CHAR) {
        fprintf(cg->out, "    movsbq (%%rcx), %%rax\n");
    } else if (ty && ty->kind == HIR_TY_INT) {
        fprintf(cg->out, "    movslq (%%rcx), %%rax\n");
    } else {
        fprintf(cg->out, "    movq (%%rcx), %%rax\n");
    }
}

// Stores `%rax` into `place` using the destination's byte width
static void emit_store_place(CodegenCtx *cg, MirPlace place, const HirType *ty) {
    // Save value in %rdx while computing destination address in %rcx
    fprintf(cg->out, "    movq %%rax, %%rdx\n");
    emit_place_addr(cg, place);
    if (ty && ty->kind == HIR_TY_CHAR) {
        fprintf(cg->out, "    movb %%dl, (%%rcx)\n");
    } else if (ty && ty->kind == HIR_TY_INT) {
        fprintf(cg->out, "    movl %%edx, (%%rcx)\n");
    } else {
        fprintf(cg->out, "    movq %%rdx, (%%rcx)\n");
    }
}

// Evaluates `op` and places its 64-bit value (or sign-extended 32-bit int) into `%rax`
static void emit_load_operand(CodegenCtx *cg, MirOperand op) {
    switch (op.kind) {
        case MIR_OP_CONST_INT:
            fprintf(cg->out, "    movq $%lld, %%rax\n", op.int_val);
            break;
        case MIR_OP_CONST_FLOAT: {
            // Bit-cast double/float bits into integer register for simple transport
            long long bits = 0;
            memcpy(&bits, &op.float_val, sizeof(double));
            fprintf(cg->out, "    movabsq $%lld, %%rax\n", bits);
            break;
        }
        case MIR_OP_CONST_STR: {
            int str_id = cg->string_lit_count++;
            fprintf(cg->out, "    .section .rodata\n");
            fprintf(cg->out, ".LC_%s_%d:\n", cg->body->name, str_id);
            fprintf(cg->out, "    .string \"");
            for (const char *p = op.str_val; *p; p++) {
                if (*p == '\n') fprintf(cg->out, "\\n");
                else if (*p == '\t') fprintf(cg->out, "\\t");
                else if (*p == '"') fprintf(cg->out, "\\\"");
                else if (*p == '\\') fprintf(cg->out, "\\\\");
                else fputc(*p, cg->out);
            }
            fprintf(cg->out, "\"\n");
            fprintf(cg->out, "    .text\n");
            fprintf(cg->out, "    leaq .LC_%s_%d(%%rip), %%rax\n", cg->body->name, str_id);
            break;
        }
        case MIR_OP_COPY:
            emit_load_place(cg, op.place, op.type);
            break;
    }
}

static HirType *get_place_type(const MirBody *body, MirPlace place) {
    if (place.field) return place.field->type;
    HirType *base = body->locals[place.local].type;
    if (place.deref && base && base->kind == HIR_TY_POINTER) {
        return base->pointee;
    }
    return base;
}

// Copies `size` bytes from the address in `%rsi` to the address in `%rcx` (uses `%rax`)
static void emit_copy_bytes(CodegenCtx *cg, size_t size) {
    size_t off = 0;
    for (; off + 8 <= size; off += 8) {
        fprintf(cg->out, "    movq %zu(%%rsi), %%rax\n", off);
        fprintf(cg->out, "    movq %%rax, %zu(%%rcx)\n", off);
    }
    if (off + 4 <= size) {
        fprintf(cg->out, "    movl %zu(%%rsi), %%eax\n", off);
        fprintf(cg->out, "    movl %%eax, %zu(%%rcx)\n", off);
        off += 4;
    }
    if (off + 2 <= size) {
        fprintf(cg->out, "    movw %zu(%%rsi), %%ax\n", off);
        fprintf(cg->out, "    movw %%ax, %zu(%%rcx)\n", off);
        off += 2;
    }
    if (off < size) {
        fprintf(cg->out, "    movb %zu(%%rsi), %%al\n", off);
        fprintf(cg->out, "    movb %%al, %zu(%%rcx)\n", off);
    }
}

static void emit_stmt(CodegenCtx *cg, MirStmt stmt) {
    if (stmt.kind == MIR_STMT_STORAGE_DEAD) return;
    if (stmt.kind == MIR_STMT_ASSERT) {
        // Bounds check: unsigned compare also catches negative indices
        emit_load_operand(cg, stmt.assert_.operand);
        fprintf(cg->out, "    cmpq $%lld, %%rax\n", stmt.assert_.len);
        char what[128];
        snprintf(what, sizeof(what), "index out of bounds: the len is %lld but the index is %%lld",
                 stmt.assert_.len);
        emit_panic_branch(cg, "jae", stmt.span, what);
        return;
    }
    if (stmt.kind != MIR_STMT_ASSIGN) return;
    bool checks = cg->opts && cg->opts->overflow_checks;

    MirPlace lhs = stmt.assign.lhs;
    MirRvalue rhs = stmt.assign.rhs;
    HirType *lhs_ty = get_place_type(cg->body, lhs);

    switch (rhs.kind) {
        case MIR_RV_USE:
            if (lhs_ty && lhs_ty->kind == HIR_TY_STRUCT && rhs.use.kind == MIR_OP_COPY) {
                // Aggregate copy: move the whole struct, not just one 8-byte word
                emit_place_addr(cg, rhs.use.place);
                fprintf(cg->out, "    movq %%rcx, %%rsi\n");
                emit_place_addr(cg, lhs);
                emit_copy_bytes(cg, lhs_ty->size);
                break;
            }
            emit_load_operand(cg, rhs.use);
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_REF:
            emit_place_addr(cg, rhs.ref_place);
            fprintf(cg->out, "    movq %%rcx, %%rax\n");
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_UNARY:
            emit_load_operand(cg, rhs.unary.operand);
            if (rhs.unary.op == TOKEN_MINUS) {
                fprintf(cg->out, "    negq %%rax\n");
                if (checks && lhs_ty && lhs_ty->kind == HIR_TY_INT &&
                    is_int_like_ty(rhs.unary.operand.type)) {
                    emit_i32_overflow_check(cg, stmt.span, "attempt to negate with overflow");
                }
            } else if (rhs.unary.op == TOKEN_TILDE) {
                fprintf(cg->out, "    notq %%rax\n");
            } else if (rhs.unary.op == TOKEN_BANG) {
                fprintf(cg->out, "    cmpq $0, %%rax\n");
                fprintf(cg->out, "    sete %%al\n");
                fprintf(cg->out, "    movzbq %%al, %%rax\n");
            }
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_BINARY: {
            // Evaluate lhs -> push to stack -> evaluate rhs -> pop lhs into %rdi
            emit_load_operand(cg, rhs.binary.lhs);
            fprintf(cg->out, "    pushq %%rax\n");
            emit_load_operand(cg, rhs.binary.rhs);
            fprintf(cg->out, "    movq %%rax, %%rsi\n"); // rhs in %rsi
            fprintf(cg->out, "    popq %%rax\n");        // lhs in %rax

            // Scale integer offset by element size for pointer/array arithmetic (`ptr + int` or `arr + int`)
            if (rhs.binary.lhs.type &&
                (rhs.binary.lhs.type->kind == HIR_TY_POINTER ||
                 rhs.binary.lhs.type->kind == HIR_TY_ARRAY) &&
                (rhs.binary.op == TOKEN_PLUS || rhs.binary.op == TOKEN_MINUS)) {
                size_t elem_sz = (rhs.binary.lhs.type->kind == HIR_TY_ARRAY)
                                     ? rhs.binary.lhs.type->array.elem->size
                                     : rhs.binary.lhs.type->pointee->size;
                if (elem_sz > 1) {
                    fprintf(cg->out, "    imulq $%zu, %%rsi\n", elem_sz);
                }
            }

            // Integer (non-pointer) arithmetic gets Rust's runtime checks
            bool int_arith = is_int_like_ty(rhs.binary.lhs.type) && is_int_like_ty(rhs.binary.rhs.type);
            bool i32_result = int_arith && lhs_ty && lhs_ty->kind == HIR_TY_INT;
            TokenType bop = rhs.binary.op;

            if (int_arith && (bop == TOKEN_SLASH || bop == TOKEN_PERCENT)) {
                // Always checked in Rust, regardless of `overflow-checks`
                fprintf(cg->out, "    testq %%rsi, %%rsi\n");
                emit_panic_branch(cg, "je", stmt.span, bop == TOKEN_SLASH
                    ? "attempt to divide by zero"
                    : "attempt to calculate the remainder with a divisor of zero");
                if (i32_result) {
                    // INT_MIN / -1 overflows (and INT_MIN % -1 panics in Rust too)
                    int id_skip = cg->panic_count; // unique local label
                    fprintf(cg->out, "    cmpq $-1, %%rsi\n");
                    fprintf(cg->out, "    jne .L_divok_%d\n", id_skip);
                    fprintf(cg->out, "    cmpq $-2147483648, %%rax\n");
                    emit_panic_branch(cg, "je", stmt.span, bop == TOKEN_SLASH
                        ? "attempt to divide with overflow"
                        : "attempt to calculate the remainder with overflow");
                    fprintf(cg->out, ".L_divok_%d:\n", id_skip);
                }
            }
            if (checks && int_arith && (bop == TOKEN_LSHIFT || bop == TOKEN_RSHIFT)) {
                fprintf(cg->out, "    cmpq $32, %%rsi\n");
                emit_panic_branch(cg, "jae", stmt.span, bop == TOKEN_LSHIFT
                    ? "attempt to shift left with overflow"
                    : "attempt to shift right with overflow");
            }

            switch (rhs.binary.op) {
                case TOKEN_PLUS:
                    fprintf(cg->out, "    addq %%rsi, %%rax\n");
                    if (checks && i32_result) emit_i32_overflow_check(cg, stmt.span, "attempt to add with overflow");
                    break;
                case TOKEN_MINUS:
                    fprintf(cg->out, "    subq %%rsi, %%rax\n");
                    if (checks && i32_result) emit_i32_overflow_check(cg, stmt.span, "attempt to subtract with overflow");
                    break;
                case TOKEN_STAR:
                    fprintf(cg->out, "    imulq %%rsi, %%rax\n");
                    if (checks && i32_result) emit_i32_overflow_check(cg, stmt.span, "attempt to multiply with overflow");
                    break;
                case TOKEN_SLASH:
                    fprintf(cg->out, "    cqto\n");
                    fprintf(cg->out, "    idivq %%rsi\n");
                    break;
                case TOKEN_PERCENT:
                    fprintf(cg->out, "    cqto\n");
                    fprintf(cg->out, "    idivq %%rsi\n");
                    fprintf(cg->out, "    movq %%rdx, %%rax\n");
                    break;
                case TOKEN_AMPERSAND:
                    fprintf(cg->out, "    andq %%rsi, %%rax\n");
                    break;
                case TOKEN_PIPE:
                    fprintf(cg->out, "    orq %%rsi, %%rax\n");
                    break;
                case TOKEN_CARET:
                    fprintf(cg->out, "    xorq %%rsi, %%rax\n");
                    break;
                case TOKEN_LSHIFT:
                    fprintf(cg->out, "    movq %%rsi, %%rcx\n");
                    fprintf(cg->out, "    salq %%cl, %%rax\n");
                    break;
                case TOKEN_RSHIFT:
                    // Operands are sign-extended to 64 bits, so `sar` is C's signed `>>`
                    fprintf(cg->out, "    movq %%rsi, %%rcx\n");
                    fprintf(cg->out, "    sarq %%cl, %%rax\n");
                    break;
                case TOKEN_EQUAL_EQUAL:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    sete %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_BANG_EQUAL:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    setne %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_LT:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    setl %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_LT_EQUAL:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    setle %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_GT:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    setg %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_GT_EQUAL:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    setge %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_AMP_AMP:
                    fprintf(cg->out, "    cmpq $0, %%rax\n");
                    fprintf(cg->out, "    setne %%al\n");
                    fprintf(cg->out, "    cmpq $0, %%rsi\n");
                    fprintf(cg->out, "    setne %%sil\n");
                    fprintf(cg->out, "    andb %%sil, %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_PIPE_PIPE:
                    fprintf(cg->out, "    orq %%rsi, %%rax\n");
                    fprintf(cg->out, "    setne %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                default:
                    fprintf(stderr, "codegen: unhandled binary operator %d\n", (int)rhs.binary.op);
                    abort();
            }
            emit_store_place(cg, lhs, lhs_ty);
            break;
        }

        case MIR_RV_CALL: {
            // System V AMD64: first 6 integer args in registers, the rest on the stack
            // (args[6] at the lowest address). %rsp must be 16-byte aligned at `call`.
            int argc = rhs.call.arg_count;
            int reg_argc = argc < 6 ? argc : 6;
            int stack_argc = argc - reg_argc;
            bool needs_pad = (stack_argc % 2) != 0;
            if (needs_pad) {
                fprintf(cg->out, "    subq $8, %%rsp\n");
            }
            // Stack args stay pushed through the call, pushed right-to-left
            for (int i = argc - 1; i >= reg_argc; i--) {
                emit_load_operand(cg, rhs.call.args[i]);
                fprintf(cg->out, "    pushq %%rax\n");
            }
            // Register args: evaluate all first (loads clobber %rcx), then pop into ABI registers
            for (int i = reg_argc - 1; i >= 0; i--) {
                emit_load_operand(cg, rhs.call.args[i]);
                fprintf(cg->out, "    pushq %%rax\n");
            }
            for (int i = 0; i < reg_argc; i++) {
                fprintf(cg->out, "    popq %s\n", ARG_REGS_64[i]);
            }

            // Clear %al for variadic C functions like printf()
            fprintf(cg->out, "    xorl %%eax, %%eax\n");
            fprintf(cg->out, "    call %s@PLT\n", rhs.call.func_name);

            int cleanup = 8 * stack_argc + (needs_pad ? 8 : 0);
            if (cleanup > 0) {
                fprintf(cg->out, "    addq $%d, %%rsp\n", cleanup);
            }

            if (lhs_ty && lhs_ty->kind != HIR_TY_VOID) {
                emit_store_place(cg, lhs, lhs_ty);
            }
            break;
        }
    }
}

static void emit_terminator(CodegenCtx *cg, MirTerminator term) {
    switch (term.kind) {
        case MIR_TERM_NONE:
            break;
        case MIR_TERM_GOTO:
            fprintf(cg->out, "    jmp .L_%s_bb%u\n", cg->body->name, term.goto_target);
            break;
        case MIR_TERM_SWITCH_INT:
            emit_load_operand(cg, term.switch_int.cond);
            fprintf(cg->out, "    cmpq $0, %%rax\n");
            fprintf(cg->out, "    jne .L_%s_bb%u\n", cg->body->name, term.switch_int.then_bb);
            fprintf(cg->out, "    jmp .L_%s_bb%u\n", cg->body->name, term.switch_int.else_bb);
            break;
        case MIR_TERM_RETURN:
            if (term.has_return_val) {
                emit_load_operand(cg, term.return_val);
            } else {
                fprintf(cg->out, "    xorl %%eax, %%eax\n");
            }
            fprintf(cg->out, "    jmp .L_%s_epilogue\n", cg->body->name);
            break;
    }
}

static void emit_function(CodegenCtx *cg, const MirBody *body) {
    // Skip forward declarations with empty bodies (e.g., `void *malloc(int size);`)
    if (body->block_count == 0 ||
        (body->block_count == 1 && body->blocks[0].stmt_count == 0 &&
         body->blocks[0].terminator.kind == MIR_TERM_NONE)) {
        return;
    }

    cg->body = body;
    cg->local_offsets = calloc(body->local_count > 0 ? body->local_count : 1, sizeof(int));

    // Assign stack offsets from %rbp for every local and parameter
    int current_offset = 0;
    for (uint32_t i = 0; i < body->local_count; i++) {
        size_t sz = body->locals[i].type ? body->locals[i].type->size : 8;
        if (sz < 8) sz = 8;
        current_offset += (int)sz;
        cg->local_offsets[i] = -current_offset;
    }
    cg->frame_size = (int)align_up_16((size_t)current_offset);

    fprintf(cg->out, "    .globl %s\n", body->name);
    fprintf(cg->out, "    .type %s, @function\n", body->name);
    fprintf(cg->out, "%s:\n", body->name);
    fprintf(cg->out, "    pushq %%rbp\n");
    fprintf(cg->out, "    movq %%rsp, %%rbp\n");
    if (cg->frame_size > 0) {
        fprintf(cg->out, "    subq $%d, %%rsp\n", cg->frame_size);
    }

    // Spill incoming System V ABI register arguments into their stack slots
    int max_reg_params = body->param_count < 6 ? body->param_count : 6;
    for (int p = 0; p < max_reg_params; p++) {
        HirType *pty = body->locals[p].type;
        int off = cg->local_offsets[p];
        if (pty && (pty->kind == HIR_TY_INT || pty->kind == HIR_TY_CHAR)) {
            fprintf(cg->out, "    movl %s, %d(%%rbp)\n", ARG_REGS_32[p], off);
        } else {
            fprintf(cg->out, "    movq %s, %d(%%rbp)\n", ARG_REGS_64[p], off);
        }
    }
    // Copy stack-passed parameters (7th onward) from the caller's frame: 16(%rbp), 24(%rbp), ...
    for (int p = 6; p < body->param_count; p++) {
        HirType *pty = body->locals[p].type;
        int off = cg->local_offsets[p];
        int src = 16 + 8 * (p - 6);
        if (pty && pty->kind == HIR_TY_CHAR) {
            fprintf(cg->out, "    movb %d(%%rbp), %%al\n", src);
            fprintf(cg->out, "    movb %%al, %d(%%rbp)\n", off);
        } else if (pty && pty->kind == HIR_TY_INT) {
            fprintf(cg->out, "    movl %d(%%rbp), %%eax\n", src);
            fprintf(cg->out, "    movl %%eax, %d(%%rbp)\n", off);
        } else {
            fprintf(cg->out, "    movq %d(%%rbp), %%rax\n", src);
            fprintf(cg->out, "    movq %%rax, %d(%%rbp)\n", off);
        }
    }

    // Emit each MIR basic block in sequence
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        fprintf(cg->out, ".L_%s_bb%u:\n", body->name, bb->id);
        for (int s = 0; s < bb->stmt_count; s++) {
            emit_stmt(cg, bb->stmts[s]);
        }
        emit_terminator(cg, bb->terminator);
    }

    fprintf(cg->out, ".L_%s_epilogue:\n", body->name);
    fprintf(cg->out, "    leave\n");
    fprintf(cg->out, "    ret\n");
    emit_panic_stubs(cg);
    fprintf(cg->out, "    .size %s, .-%s\n\n", body->name, body->name);

    free(cg->local_offsets);
}

bool codegen_emit_x86_64(const MirModule *mir, const char *out_asm_path,
                         const CodegenOptions *opts) {
    FILE *out = fopen(out_asm_path, "w");
    if (!out) {
        perror("codegen: failed to open output assembly file");
        return false;
    }

    CodegenCtx cg = {
        .out = out,
        .body = NULL,
        .local_offsets = NULL,
        .frame_size = 0,
        .string_lit_count = 0,
        .opts = opts
    };

    fprintf(out, "    .file \"cc_rust_output.c\"\n");
    fprintf(out, "    .text\n\n");

    for (int i = 0; i < mir->body_count; i++) {
        emit_function(&cg, mir->bodies[i]);
    }

    // Mark stack as non-executable for modern Linux linkers (ld)
    fprintf(out, "    .section .note.GNU-stack,\"\",@progbits\n");

    free(cg.stubs);
    fclose(out);
    return true;
}
