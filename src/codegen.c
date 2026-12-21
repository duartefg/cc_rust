#include "codegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// System V AMD64 integer/pointer argument registers
static const char *ARG_REGS_64[6] = { "%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9" };
#define MAX_SSE_ARG_REGS 8  // %xmm0-%xmm7

// Value convention in %rax: an integer is extended to 64 bits by its signedness (so
// `unsigned int` 0xFFFFFFFF is 4294967295, `int` -1 is -1), pointers are as-is, double
// is its raw 64-bit pattern, float its raw 32-bit pattern in %eax.
static bool is_fp(const HirType *t) {
    return t && (t->kind == HIR_TY_FLOAT || t->kind == HIR_TY_DOUBLE);
}

static bool is_int(const HirType *t) {
    return hir_is_integer(t);
}

// Compared and divided as unsigned: unsigned integers, and addresses
static bool is_unsigned_like(const HirType *t) {
    return t && ((is_int(t) && t->is_unsigned) || t->kind == HIR_TY_POINTER || t->kind == HIR_TY_ARRAY);
}

static bool is_ulong(const HirType *t) {
    return t && t->kind == HIR_TY_LONG && t->is_unsigned;
}

// Re-extends the low bytes of %rax to 64 bits as integer type `t` requires
static void emit_extend(FILE *out, const HirType *t) {
    switch (t->size) {
        case 1: fprintf(out, t->is_unsigned ? "    movzbq %%al, %%rax\n" : "    movsbq %%al, %%rax\n"); break;
        case 2: fprintf(out, t->is_unsigned ? "    movzwq %%ax, %%rax\n" : "    movswq %%ax, %%rax\n"); break;
        case 4: fprintf(out, t->is_unsigned ? "    movl %%eax, %%eax\n" : "    movslq %%eax, %%rax\n"); break;
        default: break;
    }
}

// Moves the floating value in %rax into `xmm` (e.g. "%xmm0")
static void emit_rax_to_xmm(FILE *out, const HirType *t, const char *xmm) {
    if (t->kind == HIR_TY_FLOAT) fprintf(out, "    movd %%eax, %s\n", xmm);
    else                         fprintf(out, "    movq %%rax, %s\n", xmm);
}

// Moves the floating value in `xmm` back into %rax
static void emit_xmm_to_rax(FILE *out, const HirType *t, const char *xmm) {
    if (t->kind == HIR_TY_FLOAT) fprintf(out, "    movd %s, %%eax\n", xmm);
    else                         fprintf(out, "    movq %s, %%rax\n", xmm);
}

// Converts the value in %rax from type `from` to type `to` (numeric types only).
// Clobbers %rdx, %xmm0 and %xmm1. Uses the local labels 1: and 2:.
static void emit_convert(FILE *out, const HirType *from, const HirType *to) {
    if (!from || !to) return;
    bool from_fp = is_fp(from), to_fp = is_fp(to);
    if (!(from_fp || is_int(from)) || !(to_fp || is_int(to))) return;
    if (from->kind == to->kind && from->is_unsigned == to->is_unsigned) return;

    if (!from_fp && to_fp) {
        const char *sfx = to->kind == HIR_TY_DOUBLE ? "sd" : "ss";
        if (is_ulong(from)) {
            // cvtsi2s* reads a signed value: halve values with the top bit set
            // (keeping the low bit, so rounding is right), convert, and double
            fprintf(out, "    testq %%rax, %%rax\n");
            fprintf(out, "    js 1f\n");
            fprintf(out, "    cvtsi2%sq %%rax, %%xmm0\n", sfx);
            fprintf(out, "    jmp 2f\n");
            fprintf(out, "1:\n");
            fprintf(out, "    movq %%rax, %%rdx\n");
            fprintf(out, "    shrq %%rdx\n");
            fprintf(out, "    andl $1, %%eax\n");
            fprintf(out, "    orq %%rax, %%rdx\n");
            fprintf(out, "    cvtsi2%sq %%rdx, %%xmm0\n", sfx);
            fprintf(out, "    add%s %%xmm0, %%xmm0\n", sfx);
            fprintf(out, "2:\n");
        } else {
            // Every other integer is exact as a signed 64-bit value
            fprintf(out, "    cvtsi2%sq %%rax, %%xmm0\n", sfx);
        }
        emit_xmm_to_rax(out, to, "%xmm0");
    } else if (from_fp && !to_fp) {
        bool from_double = from->kind == HIR_TY_DOUBLE;
        const char *sfx = from_double ? "sd" : "ss";
        emit_rax_to_xmm(out, from, "%xmm0");
        if (is_ulong(to)) {
            // Values from 2^63 up do not fit cvtt*2si's signed result: subtract 2^63
            // first, then set the top bit
            if (from_double) {
                fprintf(out, "    movabsq $0x43e0000000000000, %%rdx\n");
                fprintf(out, "    movq %%rdx, %%xmm1\n");
            } else {
                fprintf(out, "    movl $0x5f000000, %%edx\n");
                fprintf(out, "    movd %%edx, %%xmm1\n");
            }
            fprintf(out, "    %s %%xmm1, %%xmm0\n", from_double ? "ucomisd" : "ucomiss");
            fprintf(out, "    jae 1f\n");
            fprintf(out, "    cvtt%s2siq %%xmm0, %%rax\n", sfx);
            fprintf(out, "    jmp 2f\n");
            fprintf(out, "1:\n");
            fprintf(out, "    sub%s %%xmm1, %%xmm0\n", sfx);
            fprintf(out, "    cvtt%s2siq %%xmm0, %%rax\n", sfx);
            fprintf(out, "    btcq $63, %%rax\n");
            fprintf(out, "2:\n");
        } else {
            // C truncates toward zero; every narrower type's values fit in 64 signed bits
            fprintf(out, "    cvtt%s2siq %%xmm0, %%rax\n", sfx);
            emit_extend(out, to);
        }
    } else if (from_fp && to_fp) {
        emit_rax_to_xmm(out, from, "%xmm0");
        if (to->kind == HIR_TY_DOUBLE) fprintf(out, "    cvtss2sd %%xmm0, %%xmm0\n");
        else                           fprintf(out, "    cvtsd2ss %%xmm0, %%xmm0\n");
        emit_xmm_to_rax(out, to, "%xmm0");
    } else {
        // Integer to integer: keep the low bytes, extended by the target's signedness
        emit_extend(out, to);
    }
}

// Loads a value of type `ty` from the address in %rcx into %rax
static void emit_load_from_rcx(FILE *out, const HirType *ty) {
    if (ty && is_int(ty)) {
        switch (ty->size) {
            case 1: fprintf(out, ty->is_unsigned ? "    movzbq (%%rcx), %%rax\n" : "    movsbq (%%rcx), %%rax\n"); return;
            case 2: fprintf(out, ty->is_unsigned ? "    movzwq (%%rcx), %%rax\n" : "    movswq (%%rcx), %%rax\n"); return;
            case 4: fprintf(out, ty->is_unsigned ? "    movl (%%rcx), %%eax\n" : "    movslq (%%rcx), %%rax\n"); return;
            default: break;
        }
    } else if (ty && ty->kind == HIR_TY_FLOAT) {
        fprintf(out, "    movl (%%rcx), %%eax\n");
        return;
    }
    fprintf(out, "    movq (%%rcx), %%rax\n");
}

// Stores the low bytes of %rax that make up a scalar of type `ty` to `dst` (an operand
// such as "(%rcx)" or "-8(%rbp)")
static void emit_store_rax(FILE *out, const HirType *ty, const char *dst) {
    size_t size = ty && (is_int(ty) || is_fp(ty)) ? ty->size : 8;
    switch (size) {
        case 1:  fprintf(out, "    movb %%al, %s\n", dst); break;
        case 2:  fprintf(out, "    movw %%ax, %s\n", dst); break;
        case 4:  fprintf(out, "    movl %%eax, %s\n", dst); break;
        default: fprintf(out, "    movq %%rax, %s\n", dst); break;
    }
}

typedef struct {
    FILE *out;
    const MirBody *body;
    int *local_offsets;   // Negative byte offset from %rbp for each MirLocalId
    int frame_size;       // 16-byte aligned stack frame size
    int string_lit_count;
    int label_count;      // For unique local labels (e.g. va_arg branches)

    // Variadic functions only: register save area and va_start initial values
    int va_save_off;      // %rbp offset of the 176-byte register save area
    int va_gp_offset;     // Bytes of the GPR save area used by named params (8 each)
    int va_fp_offset;     // 48 + 16 * SSE registers used by named params
    int va_overflow_off;  // %rbp offset of the first stack-passed variadic argument
} CodegenCtx;

#define VA_GP_AREA 48     // 6 GPRs * 8 bytes
#define VA_SAVE_AREA 176  // + 8 XMM registers * 16 bytes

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

// Loads the value of `place` into %rax, extended to 64 bits by the convention above
static void emit_load_place(CodegenCtx *cg, MirPlace place, const HirType *ty) {
    emit_place_addr(cg, place);
    if (ty && ty->kind == HIR_TY_ARRAY) {
        // Array-to-pointer decay: value of an array expression is its base address
        fprintf(cg->out, "    movq %%rcx, %%rax\n");
    } else {
        emit_load_from_rcx(cg->out, ty);
    }
}

// Stores `%rax` into `place` using the destination's byte width
static void emit_store_place(CodegenCtx *cg, MirPlace place, const HirType *ty) {
    // Keep the value in %rdx while computing the destination address in %rcx
    fprintf(cg->out, "    movq %%rax, %%rdx\n");
    emit_place_addr(cg, place);
    fprintf(cg->out, "    movq %%rdx, %%rax\n");
    emit_store_rax(cg->out, ty, "(%rcx)");
}

static void emit_string_bytes(FILE *out, const char *str) {
    fprintf(out, "    .string \"");
    for (const char *p = str; *p; p++) {
        if (*p == '\n') fprintf(out, "\\n");
        else if (*p == '\t') fprintf(out, "\\t");
        else if (*p == '"') fprintf(out, "\\\"");
        else if (*p == '\\') fprintf(out, "\\\\");
        else if ((unsigned char)*p < 0x20 || (unsigned char)*p >= 0x7f) fprintf(out, "\\%03o", (unsigned char)*p);
        else fputc(*p, out);
    }
    fprintf(out, "\"\n");
}

// Evaluates `op` and places its 64-bit value (or sign-extended 32-bit int) into `%rax`
static void emit_load_operand(CodegenCtx *cg, MirOperand op) {
    switch (op.kind) {
        case MIR_OP_CONST_INT:
            // `movq $imm` takes only a sign-extended 32-bit immediate
            if (op.int_val >= INT32_MIN && op.int_val <= INT32_MAX) {
                fprintf(cg->out, "    movq $%lld, %%rax\n", op.int_val);
            } else {
                fprintf(cg->out, "    movabsq $%lld, %%rax\n", op.int_val);
            }
            break;
        case MIR_OP_CONST_FLOAT: {
            // Materialize the IEEE-754 bit pattern of the literal in its own width
            if (op.type && op.type->kind == HIR_TY_FLOAT) {
                float f = (float)op.float_val;
                uint32_t bits = 0;
                memcpy(&bits, &f, sizeof(float));
                fprintf(cg->out, "    movl $%u, %%eax\n", bits);
            } else {
                long long bits = 0;
                memcpy(&bits, &op.float_val, sizeof(double));
                fprintf(cg->out, "    movabsq $%lld, %%rax\n", bits);
            }
            break;
        }
        case MIR_OP_CONST_STR: {
            int str_id = cg->string_lit_count++;
            fprintf(cg->out, "    .section .rodata\n");
            fprintf(cg->out, ".LC_%s_%d:\n", cg->body->name, str_id);
            emit_string_bytes(cg->out, op.str_val);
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

typedef enum { ARG_GPR, ARG_SSE, ARG_STACK } ArgLocKind;
typedef struct { ArgLocKind kind; int reg; } ArgLoc;

// Assigns each argument (by `args[i].type` or `types[i]`) a GPR, an SSE register, or a stack slot
static void classify_args(int argc, const MirOperand *args, HirType *const *types,
                          ArgLoc *locs, int *stack_argc, int *sse_used) {
    int gpr = 0, sse = 0, stack = 0;
    for (int i = 0; i < argc; i++) {
        const HirType *t = types ? types[i] : args[i].type;
        if (is_fp(t) && sse < MAX_SSE_ARG_REGS) {
            locs[i] = (ArgLoc){ ARG_SSE, sse++ };
        } else if (!is_fp(t) && gpr < 6) {
            locs[i] = (ArgLoc){ ARG_GPR, gpr++ };
        } else {
            locs[i] = (ArgLoc){ ARG_STACK, stack++ };
        }
    }
    *stack_argc = stack;
    *sse_used = sse;
}

static void emit_stmt(CodegenCtx *cg, MirStmt stmt) {
    if (stmt.kind == MIR_STMT_STORAGE_DEAD) return;
    if (stmt.kind != MIR_STMT_ASSIGN) return;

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

        case MIR_RV_GLOBAL_ADDR:
            fprintf(cg->out, "    leaq %s(%%rip), %%rax\n", rhs.global_name);
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_VA_START:
            // System V va_list: { gp_offset, fp_offset, overflow_arg_area, reg_save_area }
            emit_load_operand(cg, rhs.va_ap);  // %rax = address of the va_list
            fprintf(cg->out, "    movl $%d, (%%rax)\n", cg->va_gp_offset);
            fprintf(cg->out, "    movl $%d, 4(%%rax)\n", cg->va_fp_offset);
            fprintf(cg->out, "    leaq %d(%%rbp), %%rdx\n", cg->va_overflow_off);
            fprintf(cg->out, "    movq %%rdx, 8(%%rax)\n");
            fprintf(cg->out, "    leaq %d(%%rbp), %%rdx\n", cg->va_save_off);
            fprintf(cg->out, "    movq %%rdx, 16(%%rax)\n");
            break;

        case MIR_RV_VA_ARG: {
            // Take the next slot from the register save area while it lasts, else from the stack
            bool fp = is_fp(lhs_ty);
            int lbl = cg->label_count++;
            const char *name = cg->body->name;
            emit_load_operand(cg, rhs.va_ap);
            fprintf(cg->out, "    movq %%rax, %%rsi\n");                       // %rsi = va_list*
            fprintf(cg->out, "    movl %d(%%rsi), %%edx\n", fp ? 4 : 0);        // offset into save area
            fprintf(cg->out, "    cmpl $%d, %%edx\n", fp ? VA_SAVE_AREA : VA_GP_AREA);
            fprintf(cg->out, "    jae .L_%s_va_stack%d\n", name, lbl);
            fprintf(cg->out, "    movq 16(%%rsi), %%rcx\n");
            fprintf(cg->out, "    addq %%rdx, %%rcx\n");
            fprintf(cg->out, "    addl $%d, %d(%%rsi)\n", fp ? 16 : 8, fp ? 4 : 0);
            fprintf(cg->out, "    jmp .L_%s_va_load%d\n", name, lbl);
            fprintf(cg->out, ".L_%s_va_stack%d:\n", name, lbl);
            fprintf(cg->out, "    movq 8(%%rsi), %%rcx\n");
            fprintf(cg->out, "    leaq 8(%%rcx), %%rdx\n");
            fprintf(cg->out, "    movq %%rdx, 8(%%rsi)\n");
            fprintf(cg->out, ".L_%s_va_load%d:\n", name, lbl);
            emit_load_from_rcx(cg->out, lhs_ty);
            emit_store_place(cg, lhs, lhs_ty);
            break;
        }

        case MIR_RV_CAST:
            emit_load_operand(cg, rhs.cast_from);
            emit_convert(cg->out, rhs.cast_from.type, lhs_ty);
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_UNARY:
            emit_load_operand(cg, rhs.unary.operand);
            if (is_fp(rhs.unary.operand.type)) {
                const HirType *ft = rhs.unary.operand.type;
                bool is_double = ft->kind == HIR_TY_DOUBLE;
                if (rhs.unary.op == TOKEN_MINUS) {
                    // Flip the IEEE-754 sign bit
                    if (is_double) {
                        fprintf(cg->out, "    btcq $63, %%rax\n");
                    } else {
                        fprintf(cg->out, "    xorl $0x80000000, %%eax\n");
                    }
                } else if (rhs.unary.op == TOKEN_BANG) {
                    // `!x` is 1 only when x == 0.0 (NaN is unordered, so not equal)
                    emit_rax_to_xmm(cg->out, ft, "%xmm0");
                    fprintf(cg->out, "    xorps %%xmm1, %%xmm1\n");
                    fprintf(cg->out, "    %s %%xmm1, %%xmm0\n", is_double ? "ucomisd" : "ucomiss");
                    fprintf(cg->out, "    sete %%al\n");
                    fprintf(cg->out, "    setnp %%dl\n");
                    fprintf(cg->out, "    andb %%dl, %%al\n");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                }
                emit_store_place(cg, lhs, lhs_ty);
                break;
            }
            if (rhs.unary.op == TOKEN_MINUS) {
                fprintf(cg->out, "    negq %%rax\n");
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
            const HirType *lt = rhs.binary.lhs.type, *rt = rhs.binary.rhs.type;
            if (is_fp(lt) || is_fp(rt)) {
                // Typeck gives both operands the same type; convert defensively if not
                const HirType *ft = (lt && lt->kind == HIR_TY_DOUBLE) || (rt && rt->kind == HIR_TY_DOUBLE)
                                        ? (lt && lt->kind == HIR_TY_DOUBLE ? lt : rt)
                                        : (is_fp(lt) ? lt : rt);
                bool is_double = ft->kind == HIR_TY_DOUBLE;
                const char *sfx = is_double ? "sd" : "ss";
                const char *ucom = is_double ? "ucomisd" : "ucomiss";

                emit_load_operand(cg, rhs.binary.lhs);
                emit_convert(cg->out, lt, ft);
                fprintf(cg->out, "    pushq %%rax\n");
                emit_load_operand(cg, rhs.binary.rhs);
                emit_convert(cg->out, rt, ft);
                emit_rax_to_xmm(cg->out, ft, "%xmm1");   // rhs in %xmm1
                fprintf(cg->out, "    popq %%rax\n");
                emit_rax_to_xmm(cg->out, ft, "%xmm0");   // lhs in %xmm0

                // Relational ops use `seta`/`setae` (CF=0 and ZF=0), which are false when unordered
                switch (rhs.binary.op) {
                    case TOKEN_PLUS:  fprintf(cg->out, "    add%s %%xmm1, %%xmm0\n", sfx); break;
                    case TOKEN_MINUS: fprintf(cg->out, "    sub%s %%xmm1, %%xmm0\n", sfx); break;
                    case TOKEN_STAR:  fprintf(cg->out, "    mul%s %%xmm1, %%xmm0\n", sfx); break;
                    case TOKEN_SLASH: fprintf(cg->out, "    div%s %%xmm1, %%xmm0\n", sfx); break;
                    case TOKEN_EQUAL_EQUAL:
                        fprintf(cg->out, "    %s %%xmm1, %%xmm0\n", ucom);
                        fprintf(cg->out, "    sete %%al\n");
                        fprintf(cg->out, "    setnp %%dl\n");
                        fprintf(cg->out, "    andb %%dl, %%al\n");
                        break;
                    case TOKEN_BANG_EQUAL:
                        fprintf(cg->out, "    %s %%xmm1, %%xmm0\n", ucom);
                        fprintf(cg->out, "    setne %%al\n");
                        fprintf(cg->out, "    setp %%dl\n");
                        fprintf(cg->out, "    orb %%dl, %%al\n");
                        break;
                    case TOKEN_GT:
                        fprintf(cg->out, "    %s %%xmm1, %%xmm0\n", ucom);
                        fprintf(cg->out, "    seta %%al\n");
                        break;
                    case TOKEN_GT_EQUAL:
                        fprintf(cg->out, "    %s %%xmm1, %%xmm0\n", ucom);
                        fprintf(cg->out, "    setae %%al\n");
                        break;
                    case TOKEN_LT:
                        fprintf(cg->out, "    %s %%xmm0, %%xmm1\n", ucom);
                        fprintf(cg->out, "    seta %%al\n");
                        break;
                    case TOKEN_LT_EQUAL:
                        fprintf(cg->out, "    %s %%xmm0, %%xmm1\n", ucom);
                        fprintf(cg->out, "    setae %%al\n");
                        break;
                    default:
                        fprintf(stderr, "codegen: unhandled floating-point binary operator %d\n",
                                (int)rhs.binary.op);
                        abort();
                }
                switch (rhs.binary.op) {
                    case TOKEN_PLUS: case TOKEN_MINUS: case TOKEN_STAR: case TOKEN_SLASH:
                        emit_xmm_to_rax(cg->out, ft, "%xmm0");
                        emit_convert(cg->out, ft, lhs_ty);
                        break;
                    default:
                        fprintf(cg->out, "    movzbq %%al, %%rax\n");
                        break;
                }
                emit_store_place(cg, lhs, lhs_ty);
                break;
            }

            // Typeck gives both operands their common type (a shift: the left operand's
            // type), extended to 64 bits, so 64-bit operations give the right low bits.
            // Signedness picks division, right shift and comparison instructions.
            bool uns = is_unsigned_like(lt);

            // Evaluate lhs -> push to stack -> evaluate rhs -> pop lhs into %rax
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

            switch (rhs.binary.op) {
                case TOKEN_PLUS:
                    fprintf(cg->out, "    addq %%rsi, %%rax\n");
                    break;
                case TOKEN_MINUS:
                    fprintf(cg->out, "    subq %%rsi, %%rax\n");
                    break;
                case TOKEN_STAR:
                    fprintf(cg->out, "    imulq %%rsi, %%rax\n");
                    break;
                case TOKEN_SLASH:
                case TOKEN_PERCENT:
                    if (uns) {
                        fprintf(cg->out, "    xorl %%edx, %%edx\n");
                        fprintf(cg->out, "    divq %%rsi\n");
                    } else {
                        fprintf(cg->out, "    cqto\n");
                        fprintf(cg->out, "    idivq %%rsi\n");
                    }
                    if (rhs.binary.op == TOKEN_PERCENT) fprintf(cg->out, "    movq %%rdx, %%rax\n");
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
                    // The operand is extended to 64 bits by its signedness, so a 64-bit
                    // `sar` (signed) or `shr` (unsigned) gives C's `>>` for every width
                    fprintf(cg->out, "    movq %%rsi, %%rcx\n");
                    fprintf(cg->out, "    %s %%cl, %%rax\n", uns ? "shrq" : "sarq");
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
                    fprintf(cg->out, "    %s %%al\n", uns ? "setb" : "setl");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_LT_EQUAL:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    %s %%al\n", uns ? "setbe" : "setle");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_GT:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    %s %%al\n", uns ? "seta" : "setg");
                    fprintf(cg->out, "    movzbq %%al, %%rax\n");
                    break;
                case TOKEN_GT_EQUAL:
                    fprintf(cg->out, "    cmpq %%rsi, %%rax\n");
                    fprintf(cg->out, "    %s %%al\n", uns ? "setae" : "setge");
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
            // System V AMD64: integer/pointer args in the 6 GPRs, float/double args in
            // %xmm0-7, the rest on the stack in argument order (lowest address first).
            // %rsp must be 16-byte aligned at `call`.
            int argc = rhs.call.arg_count;
            ArgLoc *locs = calloc(argc > 0 ? (size_t)argc : 1, sizeof(ArgLoc));
            int stack_argc = 0, sse_used = 0;
            classify_args(argc, rhs.call.args, NULL, locs, &stack_argc, &sse_used);

            bool needs_pad = (stack_argc % 2) != 0;
            if (needs_pad) {
                fprintf(cg->out, "    subq $8, %%rsp\n");
            }
            // Stack args stay pushed through the call, pushed right-to-left
            for (int i = argc - 1; i >= 0; i--) {
                if (locs[i].kind != ARG_STACK) continue;
                emit_load_operand(cg, rhs.call.args[i]);
                fprintf(cg->out, "    pushq %%rax\n");
            }
            // Register args: evaluate all first (loads clobber %rcx), then pop into ABI registers
            for (int i = argc - 1; i >= 0; i--) {
                if (locs[i].kind == ARG_STACK) continue;
                emit_load_operand(cg, rhs.call.args[i]);
                fprintf(cg->out, "    pushq %%rax\n");
            }
            for (int i = 0; i < argc; i++) {
                if (locs[i].kind == ARG_GPR) {
                    fprintf(cg->out, "    popq %s\n", ARG_REGS_64[locs[i].reg]);
                } else if (locs[i].kind == ARG_SSE) {
                    fprintf(cg->out, "    popq %%rax\n");
                    fprintf(cg->out, "    movq %%rax, %%xmm%d\n", locs[i].reg);
                }
            }
            free(locs);

            // %al = number of vector registers used, as variadic callees like printf() expect
            fprintf(cg->out, "    movl $%d, %%eax\n", sse_used);
            fprintf(cg->out, "    call %s@PLT\n",
                    rhs.call.link_name ? rhs.call.link_name : rhs.call.func_name);

            int cleanup = 8 * stack_argc + (needs_pad ? 8 : 0);
            if (cleanup > 0) {
                fprintf(cg->out, "    addq $%d, %%rsp\n", cleanup);
            }

            if (is_fp(lhs_ty)) {
                emit_xmm_to_rax(cg->out, lhs_ty, "%xmm0");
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
            if (is_fp(term.switch_int.cond.type)) {
                // Nonzero (including NaN, which compares unordered) takes the `then` branch
                const HirType *ft = term.switch_int.cond.type;
                emit_rax_to_xmm(cg->out, ft, "%xmm0");
                fprintf(cg->out, "    xorps %%xmm1, %%xmm1\n");
                fprintf(cg->out, "    %s %%xmm1, %%xmm0\n",
                        ft->kind == HIR_TY_DOUBLE ? "ucomisd" : "ucomiss");
                fprintf(cg->out, "    jp .L_%s_bb%u\n", cg->body->name, term.switch_int.then_bb);
            } else {
                fprintf(cg->out, "    cmpq $0, %%rax\n");
            }
            fprintf(cg->out, "    jne .L_%s_bb%u\n", cg->body->name, term.switch_int.then_bb);
            fprintf(cg->out, "    jmp .L_%s_bb%u\n", cg->body->name, term.switch_int.else_bb);
            break;
        case MIR_TERM_RETURN:
            if (term.has_return_val) {
                emit_load_operand(cg, term.return_val);
                if (is_fp(cg->body->return_type)) {
                    emit_convert(cg->out, term.return_val.type, cg->body->return_type);
                    emit_rax_to_xmm(cg->out, cg->body->return_type, "%xmm0");
                }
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
    if (body->is_variadic) {
        current_offset += VA_SAVE_AREA;
        cg->va_save_off = -current_offset;
    }
    cg->frame_size = (int)align_up_16((size_t)current_offset);

    const char *sym = body->link_name;
    if (!body->is_static) fprintf(cg->out, "    .globl %s\n", sym);
    fprintf(cg->out, "    .type %s, @function\n", sym);
    fprintf(cg->out, "%s:\n", sym);
    fprintf(cg->out, "    pushq %%rbp\n");
    fprintf(cg->out, "    movq %%rsp, %%rbp\n");
    if (cg->frame_size > 0) {
        fprintf(cg->out, "    subq $%d, %%rsp\n", cg->frame_size);
    }

    // Spill incoming parameters into their stack slots: GPR and SSE registers first,
    // then stack-passed ones from the caller's frame at 16(%rbp), 24(%rbp), ...
    int pc = body->param_count;
    HirType **ptypes = calloc(pc > 0 ? (size_t)pc : 1, sizeof(HirType *));
    ArgLoc *plocs = calloc(pc > 0 ? (size_t)pc : 1, sizeof(ArgLoc));
    for (int p = 0; p < pc; p++) ptypes[p] = body->locals[p].type;
    int pstack = 0, psse = 0;
    classify_args(pc, NULL, ptypes, plocs, &pstack, &psse);

    if (body->is_variadic) {
        // Save every argument register so va_arg can walk the unnamed ones
        int pgpr = 0;
        for (int p = 0; p < pc; p++) {
            if (plocs[p].kind == ARG_GPR) pgpr++;
        }
        cg->va_gp_offset = 8 * pgpr;
        cg->va_fp_offset = VA_GP_AREA + 16 * psse;
        cg->va_overflow_off = 16 + 8 * pstack;
        for (int r = 0; r < 6; r++) {
            fprintf(cg->out, "    movq %s, %d(%%rbp)\n", ARG_REGS_64[r], cg->va_save_off + 8 * r);
        }
        for (int r = 0; r < MAX_SSE_ARG_REGS; r++) {
            fprintf(cg->out, "    movsd %%xmm%d, %d(%%rbp)\n", r, cg->va_save_off + VA_GP_AREA + 16 * r);
        }
    }
    for (int p = 0; p < pc; p++) {
        HirType *pty = ptypes[p];
        int off = cg->local_offsets[p];
        char dst[32];
        snprintf(dst, sizeof(dst), "%d(%%rbp)", off);
        if (plocs[p].kind == ARG_GPR) {
            // Only the low bytes of the register are defined, and only those are stored
            fprintf(cg->out, "    movq %s, %%rax\n", ARG_REGS_64[plocs[p].reg]);
            emit_store_rax(cg->out, pty, dst);
        } else if (plocs[p].kind == ARG_SSE) {
            fprintf(cg->out, "    %s %%xmm%d, %d(%%rbp)\n",
                    pty->kind == HIR_TY_FLOAT ? "movss" : "movsd", plocs[p].reg, off);
        } else {
            int src = 16 + 8 * plocs[p].reg;
            fprintf(cg->out, "    movq %d(%%rbp), %%rax\n", src);
            emit_store_rax(cg->out, pty, dst);
        }
    }
    free(ptypes);
    free(plocs);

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
    fprintf(cg->out, "    .size %s, .-%s\n\n", sym, sym);

    free(cg->local_offsets);
}

// A global variable: zero-filled ones go in `.bss`, the rest in `.data`
// `extern` declarations take no space here: the linker finds them elsewhere.
static void emit_global(FILE *out, const HirGlobal *g) {
    const HirType *ty = g->type;
    if (g->is_extern) return;
    if (g->init_kind == HIR_INIT_ZERO) {
        fprintf(out, "    .bss\n");
    } else {
        fprintf(out, "    .data\n");
    }
    if (!g->is_static) fprintf(out, "    .globl %s\n", g->name);
    fprintf(out, "    .align %zu\n", ty->align > 0 ? ty->align : 1);
    fprintf(out, "    .type %s, @object\n", g->name);
    fprintf(out, "    .size %s, %zu\n", g->name, ty->size);
    fprintf(out, "%s:\n", g->name);

    switch (g->init_kind) {
        case HIR_INIT_ZERO:
            fprintf(out, "    .zero %zu\n", ty->size);
            break;
        case HIR_INIT_INT:
            switch (is_int(ty) ? ty->size : 8) {
                case 1:  fprintf(out, "    .byte %lld\n", g->int_val); break;
                case 2:  fprintf(out, "    .short %lld\n", g->int_val); break;
                case 4:  fprintf(out, "    .long %lld\n", g->int_val); break;
                default: fprintf(out, "    .quad %lld\n", g->int_val); break;
            }
            break;
        case HIR_INIT_FLOAT:
            if (ty->kind == HIR_TY_FLOAT) {
                float f = (float)g->float_val;
                uint32_t bits = 0;
                memcpy(&bits, &f, sizeof(float));
                fprintf(out, "    .long %u\n", bits);
            } else {
                unsigned long long bits = 0;
                memcpy(&bits, &g->float_val, sizeof(double));
                fprintf(out, "    .quad %llu\n", bits);
            }
            break;
        case HIR_INIT_STRING:
            fprintf(out, "    .quad .LG_%s\n", g->name);
            fprintf(out, "    .section .rodata\n");
            fprintf(out, ".LG_%s:\n", g->name);
            emit_string_bytes(out, g->str_val);
            break;
    }
    fprintf(out, "    .text\n");
}

bool codegen_emit_x86_64(const MirModule *mir, const char *out_asm_path) {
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
        .string_lit_count = 0
    };

    fprintf(out, "    .file \"cc_rust_output.c\"\n");
    fprintf(out, "    .text\n\n");

    for (int i = 0; i < mir->body_count; i++) {
        emit_function(&cg, mir->bodies[i]);
    }

    for (int i = 0; i < mir->global_count; i++) {
        emit_global(out, &mir->globals[i]);
    }

    // Mark stack as non-executable for modern Linux linkers (ld)
    fprintf(out, "    .section .note.GNU-stack,\"\",@progbits\n");

    fclose(out);
    return true;
}
