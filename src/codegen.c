#include "codegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

// System V AMD64 integer/pointer argument registers
static const char *ARG_REGS_64[6] = { "%rdi", "%rsi", "%rdx", "%rcx", "%r8", "%r9" };
#define MAX_GPR_ARG_REGS 6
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

// A pointer, or an array, whose value is its address
static bool is_address(const HirType *t) {
    return t && (t->kind == HIR_TY_POINTER || t->kind == HIR_TY_ARRAY);
}

// Compared and divided as unsigned: unsigned integers, and addresses
static bool is_unsigned_like(const HirType *t) {
    return t && ((is_int(t) && t->is_unsigned) || is_address(t));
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

    if (to->kind == HIR_TY_BOOL) {   // 1 unless the value is zero; a NaN is not zero
        if (from_fp) {
            emit_rax_to_xmm(out, from, "%xmm0");
            fprintf(out, "    xorps %%xmm1, %%xmm1\n");
            fprintf(out, "    %s %%xmm1, %%xmm0\n", from->kind == HIR_TY_DOUBLE ? "ucomisd" : "ucomiss");
            fprintf(out, "    setne %%al\n");
            fprintf(out, "    setp %%dl\n");
            fprintf(out, "    orb %%dl, %%al\n");
        } else {
            fprintf(out, "    testq %%rax, %%rax\n");
            fprintf(out, "    setne %%al\n");
        }
        fprintf(out, "    movzbq %%al, %%rax\n");
        return;
    }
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

// The general registers that hold values here. %r8 and %r9 keep short-lived locals, see
// assign_registers.
typedef enum { NO_REG, RAX, RCX, RSI, R8, R9 } Reg;
static const char *const REG_64[] = { "", "%rax", "%rcx", "%rsi", "%r8", "%r9" };
static const char *const REG_32[] = { "", "%eax", "%ecx", "%esi", "%r8d", "%r9d" };
static const char *const REG_16[] = { "", "%ax", "%cx", "%si", "%r8w", "%r9w" };
static const char *const REG_8[] = { "", "%al", "%cl", "%sil", "%r8b", "%r9b" };

// Loads a value of type `ty` from `src` (such as "(%rcx)" or "-8(%rbp)") into `to`
static void emit_load(FILE *out, const HirType *ty, const char *src, Reg to) {
    size_t size = ty && (is_int(ty) || is_fp(ty)) ? ty->size : 8;
    bool uns = ty && (ty->is_unsigned || is_fp(ty));
    switch (size) {
        case 1:  fprintf(out, "    %s %s, %s\n", uns ? "movzbq" : "movsbq", src, REG_64[to]); break;
        case 2:  fprintf(out, "    %s %s, %s\n", uns ? "movzwq" : "movswq", src, REG_64[to]); break;
        case 4:  fprintf(out, "    %s %s, %s\n", uns ? "movl" : "movslq", src, uns ? REG_32[to] : REG_64[to]); break;
        default: fprintf(out, "    movq %s, %s\n", src, REG_64[to]); break;
    }
}

// Copies a value of type `ty` between registers, extended from its low bytes
static void emit_move(FILE *out, const HirType *ty, Reg from, Reg to) {
    size_t size = ty && (is_int(ty) || is_fp(ty)) ? ty->size : 8;
    emit_load(out, ty, (size == 1 ? REG_8 : size == 2 ? REG_16 : size == 4 ? REG_32 : REG_64)[from], to);
}

static void emit_load_from_rcx(FILE *out, const HirType *ty) { emit_load(out, ty, "(%rcx)", RAX); }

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
    Reg *local_regs;      // The register that holds it instead, or NO_REG
    MirBlockId *jump_to;  // For each block, where a jump to it ends up
    MirBlockId next_bb;   // The block emitted next, which needs no jump
    int frame_size;       // Size of the stack frame, which leaves %rsp aligned for calls
    int entry_off;        // Realigned frames: %rbp offset of the saved entry stack pointer, else 0
    int string_lit_count;
    int asm_count;          // `__asm__` statements so far, for `%=`
    int label_count;      // For unique local labels (e.g. va_arg branches)

    int sret_off;         // %rbp offset of the saved hidden pointer to the return value
    int scratch_off;      // %rbp offset of 16 bytes for moving a struct to or from registers

    // Variadic functions only: register save area and va_start initial values
    int va_save_off;      // %rbp offset of the 176-byte register save area
    int va_gp_offset;     // Bytes of the GPR save area used by named params (8 each)
    int va_fp_offset;     // 48 + 16 * SSE registers used by named params
    int va_overflow_off;  // Where variadic arguments start among the stack arguments

    const HirGlobal *globals;   // The module's, to tell which are weak
    int global_count;
} CodegenCtx;

// Whether global `name` is only declared, and `weak`: it may be missing, so its address,
// which is then null, must come from the GOT
static bool is_weak_extern(const CodegenCtx *cg, InternedStr name) {
    for (int i = 0; i < cg->global_count; i++) {
        const HirGlobal *g = &cg->globals[i];
        if (g->link_name == name) return g->is_weak && g->is_extern;
    }
    return false;
}

#define VA_GP_AREA 48     // 6 GPRs * 8 bytes
#define VA_SAVE_AREA 176  // + 8 XMM registers * 16 bytes

static size_t align_up(size_t n, size_t align) {
    return (n + align - 1) & ~(align - 1);
}

// The first offset below %rbp, `used` bytes or further, whose address is a multiple of
// `align`. In every frame %rbp + 16 is a multiple of 16 and of any larger alignment the
// function needs (see emit_function).
static int frame_offset(int used, size_t align) {
    return (int)align_up((size_t)used + 16, align < 16 ? 16 : align) - 16;
}

// The register that holds all of `place`, or NO_REG
static Reg place_reg(const CodegenCtx *cg, MirPlace place) {
    return place.deref || place.field ? NO_REG : cg->local_regs[place.local];
}

// Writes the address of `place` in memory to `buf`, such as "-8(%rbp)". May load a pointer
// into %rcx for it.
#define ADDR_SIZE 48
static const char *place_addr(CodegenCtx *cg, MirPlace place, char buf[ADDR_SIZE]) {
    long offset = place.field ? (long)place.field->offset : 0;
    const char *base = "%rbp";
    Reg held = cg->local_regs[place.local];
    if (!place.deref) {
        if (held || !cg->local_offsets[place.local]) {
            fprintf(stderr, "codegen: `%s` has no memory\n", cg->body->locals[place.local].name);
            abort();
        }
        offset += cg->local_offsets[place.local];
    } else if (held) {
        base = REG_64[held];
    } else {
        fprintf(cg->out, "    movq %d(%%rbp), %%rcx\n", cg->local_offsets[place.local]);
        base = "%rcx";
    }
    if (offset) snprintf(buf, ADDR_SIZE, "%ld(%s)", offset, base);
    else        snprintf(buf, ADDR_SIZE, "(%s)", base);
    return buf;
}

// Computes the address of `place` into %rcx, and changes no other register
static void emit_place_addr(CodegenCtx *cg, MirPlace place) {
    char buf[ADDR_SIZE];
    const char *addr = place_addr(cg, place, buf);
    if (strcmp(addr, "(%rcx)") != 0) fprintf(cg->out, "    leaq %s, %%rcx\n", addr);
}

// One piece of the bytes that hold a bit-field: 1, 2, 4 or 8 of them
typedef struct {
    size_t at, size;
    const char *suffix, *r10, *r11;   // For instructions of this size
} BitPiece;

// The piece at byte `at` of the `bytes` that hold a bit-field. No other byte is touched, as
// it may be past the end of the struct, or belong to another thread.
static BitPiece bit_piece(size_t at, size_t bytes) {
    size_t left = bytes - at;
    if (left >= 8) return (BitPiece){ at, 8, "q", "%r10", "%r11" };
    if (left >= 4) return (BitPiece){ at, 4, "l", "%r10d", "%r11d" };
    if (left >= 2) return (BitPiece){ at, 2, "w", "%r10w", "%r11w" };
    return (BitPiece){ at, 1, "b", "%r10b", "%r11b" };
}

// `by` > 0 shifts left
static void emit_shift(FILE *out, int by, const char *reg) {
    if (by) fprintf(out, "    %s $%d, %s\n", by > 0 ? "shlq" : "shrq", by > 0 ? by : -by, reg);
}

// Loads bit-field `f` of the struct at (%rcx) into %rax. `emit_place_addr` has added the
// offset of its unit to %rcx already.
static void emit_load_bits(FILE *out, const HirField *f) {
    int first = f->bit_offset / 8, shift = f->bit_offset % 8;
    size_t bytes = (size_t)(shift + f->bit_width + 7) / 8;
    fprintf(out, "    xorl %%eax, %%eax\n");
    for (size_t at = 0; at < bytes;) {
        BitPiece p = bit_piece(at, bytes);
        const char *load = p.size == 8 ? "movq" : p.size == 4 ? "movl" : p.size == 2 ? "movzwl" : "movzbl";
        fprintf(out, "    %s %zu(%%rcx), %s\n", load, first + at, p.size == 8 ? "%r10" : "%r10d");
        emit_shift(out, (int)at * 8 - shift, "%r10");
        fprintf(out, "    orq %%r10, %%rax\n");
        at += p.size;
    }
    if (f->bit_width < 64) {
        fprintf(out, "    shlq $%d, %%rax\n", 64 - f->bit_width);
        fprintf(out, "    %s $%d, %%rax\n", f->type->is_unsigned ? "shrq" : "sarq", 64 - f->bit_width);
    }
}

// Stores the low bits of %rax into bit-field `f`, and leaves the bits around it alone
static void emit_store_bits(FILE *out, const HirField *f) {
    int first = f->bit_offset / 8, shift = f->bit_offset % 8;
    size_t bytes = (size_t)(shift + f->bit_width + 7) / 8;
    for (size_t at = 0; at < bytes;) {
        BitPiece p = bit_piece(at, bytes);
        int lo = shift > (int)at * 8 ? shift - (int)at * 8 : 0;       // The field's bits in this piece
        int hi = shift + f->bit_width - (int)at * 8;
        if (hi > (int)p.size * 8) hi = (int)p.size * 8;
        unsigned long long mask = (hi - lo == 64 ? ~0ULL : (1ULL << (hi - lo)) - 1) << lo;
        fprintf(out, "    movq %%rax, %%r10\n");
        emit_shift(out, shift - (int)at * 8, "%r10");
        fprintf(out, "    movabsq $%lld, %%r11\n", (long long)mask);
        fprintf(out, "    andq %%r11, %%r10\n");
        fprintf(out, "    notq %%r11\n");
        fprintf(out, "    and%s %s, %zu(%%rcx)\n", p.suffix, p.r11, first + at);
        fprintf(out, "    or%s %s, %zu(%%rcx)\n", p.suffix, p.r10, first + at);
        at += p.size;
    }
}

// Loads the value of `place` into `to`, extended to 64 bits by the convention above. Changes
// %rcx, and for a bit-field %r10. Loading into %rsi keeps %rax.
static void emit_load_place(CodegenCtx *cg, MirPlace place, const HirType *ty, Reg to) {
    char buf[ADDR_SIZE];
    Reg held = place_reg(cg, place);
    if (held) {
        emit_move(cg->out, ty, held, to);
    } else if (place.field && place.field->bit_width) {
        emit_place_addr(cg, place);
        if (to != RAX) fprintf(cg->out, "    movq %%rax, %%rdx\n");
        emit_load_bits(cg->out, place.field);
        if (to != RAX) fprintf(cg->out, "    movq %%rax, %s\n    movq %%rdx, %%rax\n", REG_64[to]);
    } else if (ty && ty->kind == HIR_TY_ARRAY) {
        // Array-to-pointer decay: value of an array expression is its base address
        fprintf(cg->out, "    leaq %s, %s\n", place_addr(cg, place, buf), REG_64[to]);
    } else {
        emit_load(cg->out, ty, place_addr(cg, place, buf), to);
    }
}

// Stores `%rax` into `place` using the destination's byte width
static void emit_store_place(CodegenCtx *cg, MirPlace place, const HirType *ty) {
    char buf[ADDR_SIZE];
    Reg held = place_reg(cg, place);
    if (held) {
        emit_move(cg->out, ty, RAX, held);
    } else if (place.field && place.field->bit_width) {
        emit_place_addr(cg, place);
        emit_store_bits(cg->out, place.field);
    } else {
        emit_store_rax(cg->out, ty, place_addr(cg, place, buf));
    }
}

// `len` characters of `str`, then a NUL if `terminate`
static void emit_string_bytes(FILE *out, const char *str, size_t len, bool terminate) {
    fprintf(out, terminate ? "    .string \"" : "    .ascii \"");
    for (const char *p = str; p < str + len; p++) {
        if (*p == '\n') fprintf(out, "\\n");
        else if (*p == '\t') fprintf(out, "\\t");
        else if (*p == '"') fprintf(out, "\\\"");
        else if (*p == '\\') fprintf(out, "\\\\");
        else if ((unsigned char)*p < 0x20 || (unsigned char)*p >= 0x7f) fprintf(out, "\\%03o", (unsigned char)*p);
        else fputc(*p, out);
    }
    fprintf(out, "\"\n");
}

static bool is_imm32(long long val) { return val >= INT32_MIN && val <= INT32_MAX; }

// Puts the value of `op` into `to` by the convention above. Changes %rcx too, and for a
// bit-field %rdx and %r10. Loading into %rsi keeps %rax.
static void emit_load_operand_to(CodegenCtx *cg, MirOperand op, Reg to) {
    if (op.type && op.type->kind == HIR_TY_LONG_DOUBLE) {
        fprintf(stderr, "codegen: a `long double` does not fit in a register\n");
        abort();
    }
    switch (op.kind) {
        case MIR_OP_CONST_INT:
            // `movq $imm` takes only a sign-extended 32-bit immediate
            if (op.int_val == 0) {
                fprintf(cg->out, "    xorl %s, %s\n", REG_32[to], REG_32[to]);
            } else {
                fprintf(cg->out, "    %s $%lld, %s\n", is_imm32(op.int_val) ? "movq" : "movabsq", op.int_val, REG_64[to]);
            }
            break;
        case MIR_OP_CONST_FLOAT: {
            // Materialize the IEEE-754 bit pattern of the literal in its own width
            if (op.type && op.type->kind == HIR_TY_FLOAT) {
                float f = (float)op.float_val;
                uint32_t bits = 0;
                memcpy(&bits, &f, sizeof(float));
                fprintf(cg->out, "    movl $%u, %s\n", bits, REG_32[to]);
            } else {
                long long bits = 0;
                memcpy(&bits, &op.float_val, sizeof(double));
                fprintf(cg->out, "    movabsq $%lld, %s\n", bits, REG_64[to]);
            }
            break;
        }
        case MIR_OP_CONST_STR: {
            int str_id = cg->string_lit_count++;
            fprintf(cg->out, "    .pushsection .rodata\n");   // Back to the function's section after it
            fprintf(cg->out, ".LC_%s_%d:\n", cg->body->name, str_id);
            emit_string_bytes(cg->out, op.str_val, op.str_len, true);
            fprintf(cg->out, "    .popsection\n");
            fprintf(cg->out, "    leaq .LC_%s_%d(%%rip), %s\n", cg->body->name, str_id, REG_64[to]);
            break;
        }
        case MIR_OP_COPY:
            emit_load_place(cg, op.place, op.type, to);
            break;
    }
}

static void emit_load_operand(CodegenCtx *cg, MirOperand op) { emit_load_operand_to(cg, op, RAX); }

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

// Clears `size` bytes from the address in `%rcx` on (uses `%rax`, `%rcx`, `%rdi`)
static void emit_zero_bytes(CodegenCtx *cg, size_t size) {
    size_t off = 0;
    if (size > 128) {
        fprintf(cg->out, "    movq %%rcx, %%rdi\n");
        fprintf(cg->out, "    movabsq $%zu, %%rcx\n", size / 8);
        fprintf(cg->out, "    xorl %%eax, %%eax\n");
        fprintf(cg->out, "    rep stosq\n");
        fprintf(cg->out, "    movq %%rdi, %%rcx\n");
        size %= 8;
    }
    for (; off + 8 <= size; off += 8) fprintf(cg->out, "    movq $0, %zu(%%rcx)\n", off);
    for (; off + 4 <= size; off += 4) fprintf(cg->out, "    movl $0, %zu(%%rcx)\n", off);
    for (; off < size; off++)         fprintf(cg->out, "    movb $0, %zu(%%rcx)\n", off);
}

// ----------------------------------------------------------------------------
// `long double`: x87 extended precision
// ----------------------------------------------------------------------------
//
// A `long double` lives in memory, 10 bytes of value in 16, like a small struct. Each
// operation loads its operands onto the x87 register stack, computes there, and stores the
// result, so the stack is empty between statements. Scratch values go below %rsp, in the
// red zone that the ABI keeps for this.

static bool is_x87(const HirType *t) {
    return t && t->kind == HIR_TY_LONG_DOUBLE;
}

// Writes `long double` constant `v` at the address in %rcx, padding included (uses %rax)
static void emit_x87_const_at_rcx(CodegenCtx *cg, LongDouble v) {
    uint64_t lo, hi = 0;
    memcpy(&lo, v.bytes, 8);
    memcpy(&hi, v.bytes + 8, 2);
    fprintf(cg->out, "    movabsq $%lld, %%rax\n", (long long)lo);
    fprintf(cg->out, "    movq %%rax, (%%rcx)\n");
    fprintf(cg->out, "    movq $%llu, 8(%%rcx)\n", (unsigned long long)hi);
}

// The value of `op`, of any number type but `__int128`, pushed onto the x87 stack. Uses
// %rax and %rcx.
static void emit_x87_push(CodegenCtx *cg, MirOperand op) {
    char buf[ADDR_SIZE];
    if (is_x87(op.type) && op.kind == MIR_OP_CONST_FLOAT) {
        long double v = ld_value(op.ld_val);
        if (v == 0.0L && !(op.ld_val.bytes[9] & 0x80)) {
            fprintf(cg->out, "    fldz\n");
        } else if (v == 1.0L) {
            fprintf(cg->out, "    fld1\n");
        } else {
            fprintf(cg->out, "    leaq -16(%%rsp), %%rcx\n");
            emit_x87_const_at_rcx(cg, op.ld_val);
            fprintf(cg->out, "    fldt -16(%%rsp)\n");
        }
    } else if (is_x87(op.type)) {
        fprintf(cg->out, "    fldt %s\n", place_addr(cg, op.place, buf));
    } else if (is_fp(op.type)) {
        emit_load_operand(cg, op);
        fprintf(cg->out, "    movq %%rax, -8(%%rsp)\n");
        fprintf(cg->out, "    %s -8(%%rsp)\n", op.type->kind == HIR_TY_FLOAT ? "flds" : "fldl");
    } else {
        // Every integer is exact as a signed 64-bit one but an `unsigned long` from 2^63 up,
        // which loads as 2^64 less than it is
        emit_load_operand(cg, op);
        fprintf(cg->out, "    movq %%rax, -8(%%rsp)\n");
        fprintf(cg->out, "    fildq -8(%%rsp)\n");
        if (is_ulong(op.type)) {
            fprintf(cg->out, "    testq %%rax, %%rax\n");
            fprintf(cg->out, "    jns 1f\n");
            fprintf(cg->out, "    movl $0x5f800000, -12(%%rsp)\n");   // 2^64 as a `float`
            fprintf(cg->out, "    fadds -12(%%rsp)\n");
            fprintf(cg->out, "1:\n");
        }
    }
}

// Pops %st(0) into %rax as a 64-bit integer, rounded toward zero as C converts
static void emit_x87_truncate(CodegenCtx *cg) {
    fprintf(cg->out, "    fnstcw -2(%%rsp)\n");
    fprintf(cg->out, "    movzwl -2(%%rsp), %%eax\n");
    fprintf(cg->out, "    orw $0xc00, %%ax\n");
    fprintf(cg->out, "    movw %%ax, -4(%%rsp)\n");
    fprintf(cg->out, "    fldcw -4(%%rsp)\n");
    fprintf(cg->out, "    fistpq -16(%%rsp)\n");
    fprintf(cg->out, "    fldcw -2(%%rsp)\n");
    fprintf(cg->out, "    movq -16(%%rsp), %%rax\n");
}

static void emit_store_place(CodegenCtx *cg, MirPlace place, const HirType *ty);

// Pops %st(0) and stores it in `lhs`, converted to its type `to`
static void emit_x87_pop_to(CodegenCtx *cg, MirPlace lhs, const HirType *to) {
    char buf[ADDR_SIZE];
    if (is_x87(to)) {
        fprintf(cg->out, "    fstpt %s\n", place_addr(cg, lhs, buf));
        return;
    }
    if (is_fp(to)) {
        bool is_float = to->kind == HIR_TY_FLOAT;
        fprintf(cg->out, "    %s -8(%%rsp)\n", is_float ? "fstps" : "fstpl");
        fprintf(cg->out, "    %s -8(%%rsp), %s\n", is_float ? "movl" : "movq", is_float ? "%eax" : "%rax");
    } else if (to->kind == HIR_TY_BOOL) {   // 1 unless the value is zero; a NaN is not zero
        fprintf(cg->out, "    fldz\n");
        fprintf(cg->out, "    fucomip %%st(1), %%st\n");
        fprintf(cg->out, "    fstp %%st(0)\n");
        fprintf(cg->out, "    setne %%al\n");
        fprintf(cg->out, "    setp %%dl\n");
        fprintf(cg->out, "    orb %%dl, %%al\n");
        fprintf(cg->out, "    movzbq %%al, %%rax\n");
    } else if (is_ulong(to)) {
        // Values from 2^63 up do not fit `fistp`'s signed result: subtract 2^63 first, then
        // set the top bit
        fprintf(cg->out, "    movl $0x5f000000, -20(%%rsp)\n");   // 2^63 as a `float`
        fprintf(cg->out, "    flds -20(%%rsp)\n");
        fprintf(cg->out, "    fucomip %%st(1), %%st\n");
        fprintf(cg->out, "    ja 1f\n");
        fprintf(cg->out, "    fsubs -20(%%rsp)\n");
        emit_x87_truncate(cg);
        fprintf(cg->out, "    btcq $63, %%rax\n");
        fprintf(cg->out, "    jmp 2f\n");
        fprintf(cg->out, "1:\n");
        emit_x87_truncate(cg);
        fprintf(cg->out, "2:\n");
    } else {
        emit_x87_truncate(cg);   // Every narrower type's values fit in 64 signed bits
        emit_extend(cg->out, to);
    }
    emit_store_place(cg, lhs, to);
}

// An operation on `long double` values, or a conversion to or from one. False for another
// statement.
static bool emit_x87_stmt(CodegenCtx *cg, MirPlace lhs, const HirType *lhs_ty, MirRvalue rhs) {
    switch (rhs.kind) {
        case MIR_RV_USE:
            if (!is_x87(lhs_ty) || rhs.use.kind != MIR_OP_CONST_FLOAT) return false;
            emit_place_addr(cg, lhs);
            emit_x87_const_at_rcx(cg, rhs.use.ld_val);
            return true;
        case MIR_RV_CAST:
            if (!is_x87(lhs_ty) && !is_x87(rhs.cast_from.type)) return false;
            emit_x87_push(cg, rhs.cast_from);
            emit_x87_pop_to(cg, lhs, lhs_ty);
            return true;
        case MIR_RV_UNARY: {
            if (!is_x87(rhs.unary.operand.type)) return false;
            emit_x87_push(cg, rhs.unary.operand);
            if (rhs.unary.op == TOKEN_MINUS) {
                fprintf(cg->out, "    fchs\n");
            } else if (rhs.unary.op == TOKEN_BANG) {   // 1 only when the value is 0 (not a NaN)
                fprintf(cg->out, "    fldz\n");
                fprintf(cg->out, "    fucomip %%st(1), %%st\n");
                fprintf(cg->out, "    fstp %%st(0)\n");
                fprintf(cg->out, "    sete %%al\n");
                fprintf(cg->out, "    setnp %%dl\n");
                fprintf(cg->out, "    andb %%dl, %%al\n");
                fprintf(cg->out, "    movzbq %%al, %%rax\n");
                emit_store_place(cg, lhs, lhs_ty);
                return true;
            }
            emit_x87_pop_to(cg, lhs, lhs_ty);
            return true;
        }
        case MIR_RV_BINARY: {
            if (!is_x87(rhs.binary.lhs.type) && !is_x87(rhs.binary.rhs.type)) return false;
            TokenType op = rhs.binary.op;
            // %st(0) is the left operand and %st(1) the right one, swapped for `<` and `<=`,
            // which then compare as `>` and `>=`
            bool swap = op == TOKEN_LT || op == TOKEN_LT_EQUAL;
            emit_x87_push(cg, swap ? rhs.binary.lhs : rhs.binary.rhs);
            emit_x87_push(cg, swap ? rhs.binary.rhs : rhs.binary.lhs);
            const char *arith = op == TOKEN_PLUS ? "fadd" : op == TOKEN_MINUS ? "fsub"
                              : op == TOKEN_STAR ? "fmul" : op == TOKEN_SLASH ? "fdiv" : NULL;
            if (arith) {
                fprintf(cg->out, "    %s %%st(1), %%st\n", arith);   // %st(0) = %st(0) op %st(1)
                fprintf(cg->out, "    fstp %%st(1)\n");
                emit_x87_pop_to(cg, lhs, lhs_ty);
                return true;
            }
            // Ordered comparisons use `seta`/`setae` (CF=0 and ZF=0), false when unordered
            fprintf(cg->out, "    fucomip %%st(1), %%st\n");
            fprintf(cg->out, "    fstp %%st(0)\n");
            switch (op) {
                case TOKEN_EQUAL_EQUAL:
                    fprintf(cg->out, "    sete %%al\n    setnp %%dl\n    andb %%dl, %%al\n");
                    break;
                case TOKEN_BANG_EQUAL:
                    fprintf(cg->out, "    setne %%al\n    setp %%dl\n    orb %%dl, %%al\n");
                    break;
                case TOKEN_GT: case TOKEN_LT:
                    fprintf(cg->out, "    seta %%al\n");
                    break;
                case TOKEN_GT_EQUAL: case TOKEN_LT_EQUAL:
                    fprintf(cg->out, "    setae %%al\n");
                    break;
                default:
                    fprintf(stderr, "codegen: unhandled `long double` operator %d\n", (int)op);
                    abort();
            }
            fprintf(cg->out, "    movzbq %%al, %%rax\n");
            emit_store_place(cg, lhs, lhs_ty);
            return true;
        }
        case MIR_RV_VA_ARG:
            // Always from the stack, at the next multiple of 16
            if (!is_x87(lhs_ty)) return false;
            emit_load_operand(cg, rhs.va_ap);
            fprintf(cg->out, "    movq %%rax, %%rsi\n");
            fprintf(cg->out, "    movq 8(%%rsi), %%rcx\n");
            fprintf(cg->out, "    addq $15, %%rcx\n");
            fprintf(cg->out, "    andq $-16, %%rcx\n");
            fprintf(cg->out, "    leaq 16(%%rcx), %%rdx\n");
            fprintf(cg->out, "    movq %%rdx, 8(%%rsi)\n");
            fprintf(cg->out, "    movq %%rcx, %%rsi\n");
            emit_place_addr(cg, lhs);
            emit_copy_bytes(cg, 16);
            return true;
        default:
            return false;
    }
}

// ----------------------------------------------------------------------------
// System V AMD64 parameter classification (psABI section 3.2.3)
// ----------------------------------------------------------------------------

// The class of one 8-byte piece ("eightbyte") of a value
typedef enum { CLASS_NONE, CLASS_INTEGER, CLASS_SSE, CLASS_X87, CLASS_X87UP, CLASS_MEMORY } AbiClass;

static AbiClass merge_class(AbiClass a, AbiClass b) {
    if (a == b || b == CLASS_NONE) return a;
    if (a == CLASS_NONE) return b;
    if (a == CLASS_MEMORY || b == CLASS_MEMORY) return CLASS_MEMORY;
    if (a == CLASS_INTEGER || b == CLASS_INTEGER) return CLASS_INTEGER;
    if (a != CLASS_SSE || b != CLASS_SSE) return CLASS_MEMORY;   // x87 with SSE
    return CLASS_SSE;
}

// Merges the classes of the parts of a `t` at byte `off` into the two eightbytes. A
// misaligned part, which only `packed` allows, puts the whole struct in memory.
static void classify_at(const HirType *t, size_t off, AbiClass outer[2]) {
    // Each struct, union and array is classified by itself before it is merged with what
    // surrounds it: a `float` beside an `int` is INTEGER by the time a union merges that
    // with a `long double`, though `float` with `long double` alone would mean memory
    AbiClass cls[2] = { CLASS_NONE, CLASS_NONE };
    if (t->kind == HIR_TY_STRUCT) {
        for (int i = 0; i < t->struct_def->field_count; i++) {
            const HirField *f = &t->struct_def->fields[i];
            if (f->bit_width) {
                // Only the eightbytes holding the field's bits, not its whole unit
                size_t first = (off + f->offset) * 8 + (size_t)f->bit_offset;
                for (size_t w = first / 64; w <= (first + (size_t)f->bit_width - 1) / 64; w++) {
                    cls[w] = merge_class(cls[w], CLASS_INTEGER);
                }
            } else {
                classify_at(f->type, off + f->offset, cls);
            }
        }
    } else if (t->kind == HIR_TY_ARRAY) {
        if (t->array.elem->size == 0) return;
        for (int i = 0; i < t->array.length; i++) {
            classify_at(t->array.elem, off + (size_t)i * t->array.elem->size, cls);
        }
    } else if (off % t->size != 0) {
        cls[0] = CLASS_MEMORY;
    } else if (t->kind == HIR_TY_INT128) {
        cls[0] = cls[1] = CLASS_INTEGER;   // At `off` 0: a struct with one in a later eightbyte is larger than 16
    } else if (t->kind == HIR_TY_FLOAT128 || t->kind == HIR_TY_VECTOR) {
        cls[0] = CLASS_MEMORY;   // SSE and SSEUP, which typeck does not let reach here
    } else if (t->kind == HIR_TY_LONG_DOUBLE) {
        cls[0] = CLASS_X87;
        cls[1] = CLASS_X87UP;
    } else {
        cls[off / 8] = is_fp(t) ? CLASS_SSE : CLASS_INTEGER;
    }
    if (cls[1] == CLASS_X87UP && cls[0] != CLASS_X87) cls[0] = CLASS_MEMORY;
    outer[0] = merge_class(outer[0], cls[0]);
    outer[1] = merge_class(outer[1], cls[1]);
}

// A value kept in memory and copied byte by byte: a struct, or an `__int128`, which is
// passed and returned as a struct of two integer eightbytes
static bool is_struct(const HirType *t) {
    return t && (t->kind == HIR_TY_STRUCT || t->kind == HIR_TY_INT128 || t->kind == HIR_TY_LONG_DOUBLE);
}

// Classifies a value being passed or returned. Returns its number of eightbytes, or 0 if
// it goes in memory (cls[0] is CLASS_MEMORY) or is an empty struct (CLASS_NONE).
static int classify_value(const HirType *t, AbiClass cls[2]) {
    cls[0] = cls[1] = CLASS_NONE;
    if (!is_struct(t)) {   // An array is passed as its address
        cls[0] = is_fp(t) ? CLASS_SSE : CLASS_INTEGER;
        return 1;
    }
    if (t->size == 0) return 0;
    if (t->size <= 16) {
        classify_at(t, 0, cls);
        if (cls[0] != CLASS_MEMORY && cls[1] != CLASS_MEMORY) return (int)((t->size + 7) / 8);
    }
    cls[0] = CLASS_MEMORY;
    return 0;
}

static bool returns_in_memory(const HirType *t) {
    AbiClass cls[2];
    return is_struct(t) && classify_value(t, cls) == 0 && cls[0] == CLASS_MEMORY;
}

typedef struct {
    bool on_stack;
    int words;          // In registers: how many eightbytes, 0 for an empty struct
    AbiClass cls[2];    // Register class of each: CLASS_INTEGER, CLASS_SSE, or CLASS_NONE (padding)
    int reg[2];         // Index in ARG_REGS_64, or %xmm number
    size_t stack_off;   // On the stack: byte offset from the first stack argument
    size_t staging_off; // Calls only: where the register words are gathered
} ArgLoc;

typedef struct {
    int gpr_used;
    int sse_used;
    size_t stack_size;
    size_t stack_align; // What the first stack argument must be aligned to: 16 or more
} ArgSummary;

// The alignment of `t` as an argument. That of the struct itself: a typedef or variable
// that raises it does not change how the struct is passed.
static size_t arg_align(const HirType *t) {
    if (t && (t->kind == HIR_TY_INT128 || t->kind == HIR_TY_LONG_DOUBLE)) return 16;
    return t && is_struct(t) && t->struct_def->align > 8 ? t->struct_def->align : 8;
}

// Assigns every argument its registers or stack space. A struct goes in registers whole
// or not at all; later arguments can still take registers that one did not fit in.
static ArgSummary classify_args(int argc, const MirOperand *args, HirType *const *types,
                                bool hidden_pointer, ArgLoc *locs) {
    ArgSummary sum = { .gpr_used = hidden_pointer ? 1 : 0, .stack_align = 16 };
    for (int i = 0; i < argc; i++) {
        const HirType *t = types ? types[i] : args[i].type;
        ArgLoc *loc = &locs[i];
        *loc = (ArgLoc){0};
        loc->words = classify_value(t, loc->cls);
        int gpr = 0, sse = 0;
        for (int w = 0; w < loc->words; w++) {
            if (loc->cls[w] == CLASS_INTEGER) gpr++;
            if (loc->cls[w] == CLASS_SSE) sse++;
        }
        if (loc->cls[0] == CLASS_MEMORY || loc->cls[0] == CLASS_X87 ||
            sum.gpr_used + gpr > MAX_GPR_ARG_REGS || sum.sse_used + sse > MAX_SSE_ARG_REGS) {
            loc->on_stack = true;
            size_t align = arg_align(t);
            if (align > sum.stack_align) sum.stack_align = align;
            sum.stack_size = align_up(sum.stack_size, align);
            loc->stack_off = sum.stack_size;
            sum.stack_size += is_struct(t) ? (t->size + 7) & ~(size_t)7 : 8;
            continue;
        }
        for (int w = 0; w < loc->words; w++) {
            if (loc->cls[w] == CLASS_INTEGER) loc->reg[w] = sum.gpr_used++;
            if (loc->cls[w] == CLASS_SSE) loc->reg[w] = sum.sse_used++;
        }
    }
    return sum;
}

// Moves a returned struct of up to 16 bytes between the scratch slot and the registers
// it is returned in: %rax and %rdx for integer words, %xmm0 and %xmm1 for SSE ones, in
// order, or %st(0) for a `long double`
static void emit_return_regs(CodegenCtx *cg, const HirType *ty, bool load) {
    static const char *int_regs[2] = { "%rax", "%rdx" };
    static const char *sse_regs[2] = { "%xmm0", "%xmm1" };
    AbiClass cls[2];
    int words = classify_value(ty, cls), gpr = 0, sse = 0;
    for (int w = 0; w < words; w++) {
        int off = cg->scratch_off + 8 * w;
        if (cls[w] == CLASS_X87) {
            fprintf(cg->out, "    %s %d(%%rbp)\n", load ? "fldt" : "fstpt", off);
        } else if (cls[w] == CLASS_INTEGER || cls[w] == CLASS_SSE) {
            const char *reg = cls[w] == CLASS_INTEGER ? int_regs[gpr++] : sse_regs[sse++];
            if (load) fprintf(cg->out, "    movq %d(%%rbp), %s\n", off, reg);
            else      fprintf(cg->out, "    movq %s, %d(%%rbp)\n", reg, off);
        }
    }
}

// Writes argument `op` to `off`(%rsp): a whole struct, or a scalar as one 8-byte word
static void emit_arg_to_stack(CodegenCtx *cg, MirOperand op, size_t off) {
    if (is_x87(op.type) && op.kind == MIR_OP_CONST_FLOAT) {
        fprintf(cg->out, "    leaq %zu(%%rsp), %%rcx\n", off);
        emit_x87_const_at_rcx(cg, op.ld_val);
    } else if (is_struct(op.type) && op.kind == MIR_OP_COPY) {
        emit_place_addr(cg, op.place);
        fprintf(cg->out, "    movq %%rcx, %%rsi\n");
        fprintf(cg->out, "    leaq %zu(%%rsp), %%rcx\n", off);
        emit_copy_bytes(cg, op.type->size);
    } else {
        emit_load_operand(cg, op);
        fprintf(cg->out, "    movq %%rax, %zu(%%rsp)\n", off);
    }
}

// The x86-64 registers by number (0 is %rax), in 8, 4, 2 and 1 bytes, and the high bytes
static const char *const ASM_REGS[4][16] = {
    { "%rax", "%rcx", "%rdx", "%rbx", "%rsp", "%rbp", "%rsi", "%rdi", "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15" },
    { "%eax", "%ecx", "%edx", "%ebx", "%esp", "%ebp", "%esi", "%edi", "%r8d", "%r9d", "%r10d", "%r11d", "%r12d", "%r13d", "%r14d", "%r15d" },
    { "%ax", "%cx", "%dx", "%bx", "%sp", "%bp", "%si", "%di", "%r8w", "%r9w", "%r10w", "%r11w", "%r12w", "%r13w", "%r14w", "%r15w" },
    { "%al", "%cl", "%dl", "%bl", "%spl", "%bpl", "%sil", "%dil", "%r8b", "%r9b", "%r10b", "%r11b", "%r12b", "%r13b", "%r14b", "%r15b" },
};
static const char *const ASM_HIGH[4] = { "%ah", "%ch", "%dh", "%bh" };
#define ASM_CALLEE_SAVED ((1u << 3) | (1u << 12) | (1u << 13) | (1u << 14) | (1u << 15))

static const char *asm_reg(int reg, int size) {
    return ASM_REGS[size >= 8 ? 0 : size >= 4 ? 1 : size >= 2 ? 2 : 3][reg];
}

// The free register to give an operand, callee-saved ones last
static int asm_pick(unsigned *used) {
    static const int order[] = { 0, 1, 2, 6, 7, 8, 9, 10, 11, 3, 12, 13, 14, 15 };
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        if (!(*used >> order[i] & 1)) {
            *used |= 1u << order[i];
            return order[i];
        }
    }
    return 11;   // Not reached: the type checker limits the registers operands use
}

// Writes operand `op` of `__asm__` text, in register `reg` (its address for ASM_MEM), as
// modifier `mod` asks
static void emit_asm_operand(FILE *out, const HirAsmOperand *op, int reg, char mod) {
    if (op->kind == ASM_IMM) {
        if (mod == 'n') fprintf(out, "%lld", -op->imm);
        else fprintf(out, mod == 'c' || mod == 'P' ? "%lld" : "$%lld", op->imm);
    } else if (op->kind == ASM_MEM) {
        fprintf(out, "(%s)", ASM_REGS[0][reg]);
    } else {
        int size = mod == 'q' ? 8 : mod == 'k' ? 4 : mod == 'w' ? 2 : mod == 'b' ? 1 : op->size;
        fputs(mod == 'h' ? ASM_HIGH[reg == 3 ? 3 : reg] : asm_reg(reg, size), out);
    }
}

// The text of `__asm__`, with its operands put in: `%0`, `%[name]`, `%b0`, `%%`, `%=`, and
// `{att|intel}` dialects, of which the first is used
static void emit_asm_text(CodegenCtx *cg, const HirAsm *a, const int *regs, int unique) {
    FILE *out = cg->out;
    const char *t = a->tmpl;
    fputs("    ", out);
    for (size_t i = 0; i < a->tmpl_len; i++) {
        char ch = t[i];
        if (a->is_basic) {
            fputc(ch, out);
            continue;
        }
        if (ch == '{') continue;
        if (ch == '|') {   // Skip the other dialects, to the `}`
            while (i < a->tmpl_len && t[i] != '}') i++;
            continue;
        }
        if (ch == '}') continue;
        if (ch != '%' || i + 1 >= a->tmpl_len) {
            fputc(ch, out);
            continue;
        }
        ch = t[++i];
        if (ch == '=') { fprintf(out, "%d", unique); continue; }
        if (strchr("%{|}", ch)) { fputc(ch, out); continue; }
        char mod = 0;
        if (!isdigit((unsigned char)ch) && ch != '[') mod = t[i++];
        int n = 0;
        if (t[i] == '[') {
            size_t end = i + 1;
            while (end < a->tmpl_len && t[end] != ']') end++;
            for (int k = 0; k < a->operand_count; k++) {
                const char *name = a->operands[k].name;
                if (name && strlen(name) == end - i - 1 && memcmp(name, t + i + 1, end - i - 1) == 0) n = k;
            }
            i = end;
        } else {
            while (i < a->tmpl_len && isdigit((unsigned char)t[i])) n = n * 10 + (t[i++] - '0');
            i--;
        }
        emit_asm_operand(out, &a->operands[n], regs[n], mod);
    }
    fputc('\n', out);
}

// `__asm__`: the operands are the call's arguments, put on the stack like those of a call.
// Then each goes in its register, the text runs, and the outputs are stored through their
// addresses. Callee-saved registers it uses are saved around it.
static void emit_asm(CodegenCtx *cg, MirRvalue rhs) {
    const HirAsm *a = rhs.call.asm_info;
    int n = a->operand_count;
    int regs[64] = {0};
    unsigned used = a->clobbers | (1u << 4) | (1u << 5);
    for (int i = 0; i < n; i++) {   // Named registers first
        const HirAsmOperand *op = &a->operands[i];
        if (op->kind == ASM_REG && op->fixed_reg >= 0) {
            regs[i] = op->fixed_reg;
            used |= 1u << op->fixed_reg;
        }
    }
    unsigned out_regs = 0;
    for (int i = 0; i < n; i++) {
        const HirAsmOperand *op = &a->operands[i];
        if (op->kind == ASM_IMM || (op->kind == ASM_REG && op->fixed_reg >= 0)) continue;
        if (op->match >= 0) continue;
        regs[i] = asm_pick(&used);
    }
    for (int i = 0; i < n; i++) {
        if (a->operands[i].match >= 0) regs[i] = regs[a->operands[i].match];
        if (a->operands[i].is_output && a->operands[i].kind == ASM_REG) out_regs |= 1u << regs[i];
    }
    // Saved registers, and the arguments, keep %rsp aligned to 16
    unsigned saved = used & ASM_CALLEE_SAVED;
    int pushes = 0;
    for (int r = 0; r < 16; r++) {
        if (saved >> r & 1) {
            fprintf(cg->out, "    pushq %s\n", ASM_REGS[0][r]);
            pushes++;
        }
    }
    size_t area = align_up(8 * (size_t)n + (pushes % 2 ? 8 : 0), 16);
    if (area > 0) fprintf(cg->out, "    subq $%zu, %%rsp\n", area);
    for (int i = 0; i < n; i++) {
        if (a->operands[i].kind != ASM_IMM) emit_arg_to_stack(cg, rhs.call.args[i], 8 * (size_t)i);
    }
    // Outputs first, so that an input matching one goes in after it
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            const HirAsmOperand *op = &a->operands[i];
            if (op->is_output != (pass == 0) || op->kind == ASM_IMM) continue;
            if (op->kind == ASM_REG && op->is_output && !op->is_readwrite) continue;
            fprintf(cg->out, "    movq %d(%%rsp), %s\n", 8 * i, ASM_REGS[0][regs[i]]);
            if (op->kind == ASM_REG && op->is_output) {   // "+r": its value, through its address
                const char *r64 = ASM_REGS[0][regs[i]];
                switch (op->size) {
                    case 1: fprintf(cg->out, "    movzbl (%s), %s\n", r64, asm_reg(regs[i], 4)); break;
                    case 2: fprintf(cg->out, "    movzwl (%s), %s\n", r64, asm_reg(regs[i], 4)); break;
                    case 4: fprintf(cg->out, "    movl (%s), %s\n", r64, asm_reg(regs[i], 4)); break;
                    default: fprintf(cg->out, "    movq (%s), %s\n", r64, r64); break;
                }
            }
        }
    }
    emit_asm_text(cg, a, regs, cg->asm_count++);
    // Each output's address goes in a register that holds no output
    unsigned spare_used = out_regs | (1u << 4) | (1u << 5);
    int spare = asm_pick(&spare_used);
    for (int i = 0; i < n; i++) {
        const HirAsmOperand *op = &a->operands[i];
        if (!op->is_output || op->kind != ASM_REG) continue;
        fprintf(cg->out, "    movq %d(%%rsp), %s\n", 8 * i, ASM_REGS[0][spare]);
        const char *mov = op->size == 1 ? "movb" : op->size == 2 ? "movw" : op->size == 4 ? "movl" : "movq";
        fprintf(cg->out, "    %s %s, (%s)\n", mov, asm_reg(regs[i], op->size), ASM_REGS[0][spare]);
    }
    if (area > 0) fprintf(cg->out, "    addq $%zu, %%rsp\n", area);
    for (int r = 15; r >= 0; r--) {
        if (saved >> r & 1) fprintf(cg->out, "    popq %s\n", ASM_REGS[0][r]);
    }
}

// Register `reg` (as in ASM_REGS) in `size` bytes, and the suffix of an instruction on that size
static const char *sized_reg(int reg, size_t size) { return asm_reg(reg, (int)size); }
static char size_suffix(size_t size) { return size == 1 ? 'b' : size == 2 ? 'w' : size == 4 ? 'l' : 'q'; }

enum { R_AX = 0, R_CX = 1, R_DX = 2, R_SI = 6, R_DI = 7 };

// A gcc atomic built-in (HirAtomicOp), expanded. The arguments are put on the stack like those
// of a call, then the pointer goes in %rdi and the next two in %rsi and %rdx. The result is
// in %rax. A `lock` instruction, or `xchg` with memory, is a full barrier, as `mfence` is, so
// every memory order gets the strongest one.
static void emit_atomic(CodegenCtx *cg, MirPlace lhs, const HirType *lhs_ty, MirRvalue rhs) {
    FILE *out = cg->out;
    int op = rhs.call.atomic_op, n = rhs.call.arg_count;
    size_t area = align_up(8 * (size_t)n, 16);
    if (area > 0) fprintf(out, "    subq $%zu, %%rsp\n", area);
    for (int i = 0; i < n; i++) emit_arg_to_stack(cg, rhs.call.args[i], 8 * (size_t)i);
    static const char *const arg_regs[] = { "%rdi", "%rsi", "%rdx" };
    for (int i = 0; i < n && i < 3; i++) fprintf(out, "    movq %d(%%rsp), %s\n", 8 * i, arg_regs[i]);
    if (area > 0) fprintf(out, "    addq $%zu, %%rsp\n", area);

    const HirType *t = n > 0 && rhs.call.args[0].type && rhs.call.args[0].type->kind == HIR_TY_POINTER
                           ? rhs.call.args[0].type->pointee : NULL;
    size_t z = op == ATOMIC_TEST_AND_SET || op == ATOMIC_CLEAR || !t ? 1 : t->size;
    char s = size_suffix(z);
    const char *ax = sized_reg(R_AX, z), *cx = sized_reg(R_CX, z), *dx = sized_reg(R_DX, z), *si = sized_reg(R_SI, z);
    int label = cg->asm_count++;
    switch (op) {
        case ATOMIC_LOAD_N:
            fprintf(out, "    mov%c (%%rdi), %s\n", s, ax);
            break;
        case ATOMIC_STORE_N:
            fprintf(out, "    xchg%c %s, (%%rdi)\n", s, si);
            break;
        case ATOMIC_EXCHANGE_N:
            fprintf(out, "    movq %%rsi, %%rax\n");
            fprintf(out, "    xchg%c %s, (%%rdi)\n", s, ax);
            break;
        case ATOMIC_ASSIGN:
            fprintf(out, "    movq %%rsi, %%rax\n");
            fprintf(out, "    xchg%c %s, (%%rdi)\n", s, ax);
            fprintf(out, "    movq %%rsi, %%rax\n");
            break;
        case ATOMIC_RELEASE:
            fprintf(out, "    xorl %%eax, %%eax\n");
            fprintf(out, "    xchg%c %s, (%%rdi)\n", s, ax);
            break;
        case ATOMIC_CMPXCHG_N:
        case ATOMIC_CMPXCHG:
            // On failure, what was there goes to `*expected`
            if (op == ATOMIC_CMPXCHG) fprintf(out, "    mov%c (%%rdx), %s\n", s, dx);
            fprintf(out, "    mov%c (%%rsi), %s\n", s, ax);
            fprintf(out, "    lock cmpxchg%c %s, (%%rdi)\n", s, dx);
            fprintf(out, "    sete %%cl\n");
            fprintf(out, "    je .Latomic%d\n", label);
            fprintf(out, "    mov%c %s, (%%rsi)\n", s, ax);
            fprintf(out, ".Latomic%d:\n", label);
            fprintf(out, "    movzbl %%cl, %%eax\n");
            break;
        case ATOMIC_BOOL_CAS:
        case ATOMIC_VAL_CAS:
            fprintf(out, "    movq %%rsi, %%rax\n");
            fprintf(out, "    lock cmpxchg%c %s, (%%rdi)\n", s, dx);
            if (op == ATOMIC_BOOL_CAS) {
                fprintf(out, "    sete %%al\n");
                fprintf(out, "    movzbl %%al, %%eax\n");
            }
            break;
        case ATOMIC_LOAD:
            fprintf(out, "    mov%c (%%rdi), %s\n", s, ax);
            fprintf(out, "    mov%c %s, (%%rsi)\n", s, ax);
            break;
        case ATOMIC_STORE:
            fprintf(out, "    mov%c (%%rsi), %s\n", s, ax);
            fprintf(out, "    xchg%c %s, (%%rdi)\n", s, ax);
            break;
        case ATOMIC_EXCHANGE:
            fprintf(out, "    mov%c (%%rsi), %s\n", s, ax);
            fprintf(out, "    xchg%c %s, (%%rdi)\n", s, ax);
            fprintf(out, "    mov%c %s, (%%rdx)\n", s, ax);
            break;
        case ATOMIC_TEST_AND_SET:
            fprintf(out, "    movl $1, %%eax\n");
            fprintf(out, "    xchgb %%al, (%%rdi)\n");
            fprintf(out, "    testb %%al, %%al\n");
            fprintf(out, "    setne %%al\n");
            fprintf(out, "    movzbl %%al, %%eax\n");
            break;
        case ATOMIC_CLEAR:
            fprintf(out, "    xorl %%eax, %%eax\n");
            fprintf(out, "    xchgb %%al, (%%rdi)\n");
            break;
        case ATOMIC_FENCE:
            fprintf(out, "    mfence\n");
            break;
        case ATOMIC_SIGNAL_FENCE:
            break;
        case ATOMIC_FETCH_ADD: case ATOMIC_ADD_FETCH: case ATOMIC_FETCH_SUB: case ATOMIC_SUB_FETCH: {
            // Pointers are added to as integers, as in gcc: the value counts bytes
            bool is_sub = op == ATOMIC_FETCH_SUB || op == ATOMIC_SUB_FETCH;
            fprintf(out, "    movq %%rsi, %%rax\n");
            if (is_sub) fprintf(out, "    negq %%rax\n");
            fprintf(out, "    lock xadd%c %s, (%%rdi)\n", s, ax);
            if (op == ATOMIC_ADD_FETCH) fprintf(out, "    addq %%rsi, %%rax\n");
            if (op == ATOMIC_SUB_FETCH) fprintf(out, "    subq %%rsi, %%rax\n");
            break;
        }
        default: {   // `&`, `|`, `^` and nand: a loop until `cmpxchg` puts in the new value
            int base = op >= ATOMIC_AND_FETCH ? op - (ATOMIC_AND_FETCH - ATOMIC_FETCH_AND) : op;
            bool wants_new = op >= ATOMIC_AND_FETCH;
            const char *insn = base == ATOMIC_FETCH_OR ? "orq" : base == ATOMIC_FETCH_XOR ? "xorq" : "andq";
            fprintf(out, "    mov%c (%%rdi), %s\n", s, ax);
            fprintf(out, ".Latomic%d:\n", label);
            fprintf(out, "    movq %%rax, %%rcx\n");
            fprintf(out, "    %s %%rsi, %%rcx\n", insn);
            if (base == ATOMIC_FETCH_NAND) fprintf(out, "    notq %%rcx\n");
            fprintf(out, "    lock cmpxchg%c %s, (%%rdi)\n", s, cx);
            fprintf(out, "    jne .Latomic%d\n", label);
            if (wants_new) fprintf(out, "    movq %%rcx, %%rax\n");
            break;
        }
    }
    (void)si;
    if (!lhs_ty || lhs_ty->kind == HIR_TY_VOID) return;
    // Extended to 64 bits by the result's signedness, as other values are
    if (lhs_ty->size < 8 && lhs_ty->kind != HIR_TY_BOOL) {
        bool uns = is_unsigned_like(lhs_ty);
        if (lhs_ty->size == 4) fprintf(out, uns ? "    movl %%eax, %%eax\n" : "    movslq %%eax, %%rax\n");
        else fprintf(out, "    mov%c%cq %s, %%rax\n", uns ? 'z' : 's', size_suffix(lhs_ty->size), sized_reg(R_AX, lhs_ty->size));
    }
    emit_store_place(cg, lhs, lhs_ty);
}

static void emit_call(CodegenCtx *cg, MirPlace lhs, const HirType *lhs_ty, MirRvalue rhs) {
    int argc = rhs.call.arg_count;
    ArgLoc *locs = xcalloc(argc > 0 ? (size_t)argc : 1, sizeof(ArgLoc));
    bool sret = returns_in_memory(lhs_ty);
    ArgSummary sum = classify_args(argc, rhs.call.args, NULL, sret, locs);

    // Reserve one area below the frame: the stack arguments, at %rsp when the call is
    // made, then the words for registers, which are loaded last because evaluating an
    // argument clobbers some of them. Its size keeps %rsp aligned: the frame is aligned
    // for every call in the function.
    size_t area = sum.stack_size;
    for (int i = 0; i < argc; i++) {
        locs[i].staging_off = area;
        if (!locs[i].on_stack) area += 8 * (size_t)locs[i].words;
    }
    area = align_up(area, sum.stack_align);
    if (area > 0) fprintf(cg->out, "    subq $%zu, %%rsp\n", area);

    for (int i = 0; i < argc; i++) {
        emit_arg_to_stack(cg, rhs.call.args[i], locs[i].on_stack ? locs[i].stack_off : locs[i].staging_off);
    }
    if (rhs.call.is_indirect) {
        Reg held = cg->local_regs[rhs.call.callee];
        if (held) fprintf(cg->out, "    movq %s, %%r11\n", REG_64[held]);
        else      fprintf(cg->out, "    movq %d(%%rbp), %%r11\n", cg->local_offsets[rhs.call.callee]);
    }
    if (sret) {
        emit_place_addr(cg, lhs);
        fprintf(cg->out, "    movq %%rcx, %%rdi\n");
    }
    for (int i = 0; i < argc; i++) {
        for (int w = 0; w < locs[i].words && !locs[i].on_stack; w++) {
            size_t off = locs[i].staging_off + 8 * (size_t)w;
            if (locs[i].cls[w] == CLASS_INTEGER) {
                fprintf(cg->out, "    movq %zu(%%rsp), %s\n", off, ARG_REGS_64[locs[i].reg[w]]);
            } else if (locs[i].cls[w] == CLASS_SSE) {
                fprintf(cg->out, "    movq %zu(%%rsp), %%xmm%d\n", off, locs[i].reg[w]);
            }
        }
    }
    free(locs);

    // %al = number of vector registers used, as variadic callees like printf() expect
    fprintf(cg->out, "    movl $%d, %%eax\n", sum.sse_used);
    if (rhs.call.is_indirect) {
        // %r11 carries no argument in any call
        fprintf(cg->out, "    call *%%r11\n");
    } else {
        fprintf(cg->out, "    call %s@PLT\n", rhs.call.link_name ? rhs.call.link_name : rhs.call.func_name);
    }
    if (area > 0) fprintf(cg->out, "    addq $%zu, %%rsp\n", area);

    if (is_x87(rhs.call.result_type) && !is_x87(lhs_ty)) {
        fprintf(cg->out, "    fstp %%st(0)\n");   // Unused: the x87 stack must be left empty
        return;
    }
    if (!lhs_ty || lhs_ty->kind == HIR_TY_VOID || sret) return;   // sret: already in place
    if (is_struct(lhs_ty)) {
        emit_return_regs(cg, lhs_ty, false);
        emit_place_addr(cg, lhs);
        fprintf(cg->out, "    leaq %d(%%rbp), %%rsi\n", cg->scratch_off);
        emit_copy_bytes(cg, lhs_ty->size);
        return;
    }
    if (is_fp(lhs_ty)) emit_xmm_to_rax(cg->out, lhs_ty, "%xmm0");
    emit_store_place(cg, lhs, lhs_ty);
}

// The condition code of comparison `op`, or NULL for another operator
static const char *compare_code(TokenType op, bool uns) {
    switch (op) {
        case TOKEN_EQUAL_EQUAL: return "e";
        case TOKEN_BANG_EQUAL:  return "ne";
        case TOKEN_LT:          return uns ? "b" : "l";
        case TOKEN_LT_EQUAL:    return uns ? "be" : "le";
        case TOKEN_GT:          return uns ? "a" : "g";
        case TOKEN_GT_EQUAL:    return uns ? "ae" : "ge";
        default:                return NULL;
    }
}

// Loads the left operand into %rax, and returns the right one as an instruction can take it:
// a constant, or a register. `needs_reg` rules out constants.
static const char *emit_int_operands(CodegenCtx *cg, const MirRvalue *rhs, bool needs_reg, char buf[ADDR_SIZE]) {
    MirOperand right = rhs->binary.rhs;
    emit_load_operand(cg, rhs->binary.lhs);
    if (!needs_reg && right.kind == MIR_OP_CONST_INT && is_imm32(right.int_val)) {
        snprintf(buf, ADDR_SIZE, "$%lld", right.int_val);
        return buf;
    }
    Reg held = right.kind == MIR_OP_COPY ? place_reg(cg, right.place) : NO_REG;
    if (held && right.type == cg->body->locals[right.place.local].type) return REG_64[held];
    emit_load_operand_to(cg, right, RSI);
    return "%rsi";
}

// Compares the operands of `rhs`, which is a comparison of integers or pointers
static void emit_int_compare(CodegenCtx *cg, const MirRvalue *rhs) {
    char buf[ADDR_SIZE];
    const char *right = emit_int_operands(cg, rhs, false, buf);
    if (strcmp(right, "$0") == 0) fprintf(cg->out, "    testq %%rax, %%rax\n");
    else                          fprintf(cg->out, "    cmpq %s, %%rax\n", right);
}

// Calculates `rhs`, a binary operation on integers or pointers, into %rax.
// Typeck gives both operands their common type (a shift: the left operand's type), extended
// to 64 bits, so 64-bit operations give the right low bits. Signedness picks division, right
// shift and comparison instructions.
static void emit_int_binary(CodegenCtx *cg, MirRvalue rhs) {
    const HirType *lt = rhs.binary.lhs.type, *rt = rhs.binary.rhs.type;
    TokenType op = rhs.binary.op;
    bool uns = is_unsigned_like(lt);
    char buf[ADDR_SIZE];

    const char *code = compare_code(op, uns);
    if (code) {
        emit_int_compare(cg, &rhs);
        fprintf(cg->out, "    set%s %%al\n", code);
        fprintf(cg->out, "    movzbl %%al, %%eax\n");
        return;
    }

    bool is_sum = op == TOKEN_PLUS || op == TOKEN_MINUS;
    if (is_sum && is_address(lt)) {
        const HirType *elem = lt->kind == HIR_TY_ARRAY ? lt->array.elem : lt->pointee;
        size_t size = elem->size;
        if (op == TOKEN_MINUS && is_address(rt)) {
            // `p - q` counts elements
            fprintf(cg->out, "    subq %s, %%rax\n", emit_int_operands(cg, &rhs, false, buf));
            if (size > 1) {
                fprintf(cg->out, "    movq $%zu, %%rsi\n", size);
                fprintf(cg->out, "    cqto\n");
                fprintf(cg->out, "    idivq %%rsi\n");
            }
            return;
        }
        // An integer counts elements too
        MirOperand *right = &rhs.binary.rhs;
        if (right->kind == MIR_OP_CONST_INT && is_imm32(right->int_val) && size <= INT32_MAX) {
            right->int_val *= (long long)size;
        } else if (size != 1) {
            emit_load_operand(cg, rhs.binary.lhs);
            emit_load_operand_to(cg, *right, RSI);
            fprintf(cg->out, "    imulq $%zu, %%rsi\n", size);
            fprintf(cg->out, "    %s %%rsi, %%rax\n", op == TOKEN_PLUS ? "addq" : "subq");
            return;
        }
    }

    bool is_shift = op == TOKEN_LSHIFT || op == TOKEN_RSHIFT;
    if (is_shift && rhs.binary.rhs.kind == MIR_OP_CONST_INT) rhs.binary.rhs.int_val &= 63;   // As %cl would
    bool needs_reg = op == TOKEN_SLASH || op == TOKEN_PERCENT || op == TOKEN_AMP_AMP;
    const char *right = emit_int_operands(cg, &rhs, needs_reg, buf);
    if (is_shift && right[0] != '$') {
        fprintf(cg->out, "    movq %s, %%rcx\n", right);
        right = "%cl";
    }
    switch (op) {
        case TOKEN_PLUS:      fprintf(cg->out, "    addq %s, %%rax\n", right); break;
        case TOKEN_MINUS:     fprintf(cg->out, "    subq %s, %%rax\n", right); break;
        case TOKEN_STAR:      fprintf(cg->out, "    imulq %s, %%rax\n", right); break;
        case TOKEN_AMPERSAND: fprintf(cg->out, "    andq %s, %%rax\n", right); break;
        case TOKEN_PIPE:      fprintf(cg->out, "    orq %s, %%rax\n", right); break;
        case TOKEN_CARET:     fprintf(cg->out, "    xorq %s, %%rax\n", right); break;
        case TOKEN_LSHIFT:    fprintf(cg->out, "    salq %s, %%rax\n", right); break;
        case TOKEN_RSHIFT:
            // The operand is extended to 64 bits by its signedness, so a 64-bit `sar` (signed)
            // or `shr` (unsigned) gives C's `>>` for every width
            fprintf(cg->out, "    %s %s, %%rax\n", uns ? "shrq" : "sarq", right);
            break;
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
            if (uns) {
                fprintf(cg->out, "    xorl %%edx, %%edx\n");
                fprintf(cg->out, "    divq %s\n", right);
            } else {
                fprintf(cg->out, "    cqto\n");
                fprintf(cg->out, "    idivq %s\n", right);
            }
            if (op == TOKEN_PERCENT) fprintf(cg->out, "    movq %%rdx, %%rax\n");
            break;
        case TOKEN_AMP_AMP:
            fprintf(cg->out, "    testq %%rax, %%rax\n");
            fprintf(cg->out, "    setne %%al\n");
            fprintf(cg->out, "    testq %s, %s\n", right, right);
            fprintf(cg->out, "    setne %%dl\n");
            fprintf(cg->out, "    andb %%dl, %%al\n");
            fprintf(cg->out, "    movzbl %%al, %%eax\n");
            break;
        case TOKEN_PIPE_PIPE:
            fprintf(cg->out, "    orq %s, %%rax\n", right);
            fprintf(cg->out, "    setne %%al\n");
            fprintf(cg->out, "    movzbl %%al, %%eax\n");
            break;
        default:
            fprintf(stderr, "codegen: unhandled binary operator %d\n", (int)op);
            abort();
    }
}

static void emit_stmt(CodegenCtx *cg, MirStmt stmt) {
    if (stmt.kind == MIR_STMT_STORAGE_DEAD) return;
    if (stmt.kind != MIR_STMT_ASSIGN) return;

    MirPlace lhs = stmt.assign.lhs;
    MirRvalue rhs = stmt.assign.rhs;
    HirType *lhs_ty = get_place_type(cg->body, lhs);
    if (emit_x87_stmt(cg, lhs, lhs_ty, rhs)) return;

    switch (rhs.kind) {
        case MIR_RV_USE:
            if (is_struct(lhs_ty) && rhs.use.kind == MIR_OP_COPY) {
                // Aggregate copy: move the whole struct, not just one 8-byte word
                emit_place_addr(cg, rhs.use.place);
                fprintf(cg->out, "    movq %%rcx, %%rsi\n");
                emit_place_addr(cg, lhs);
                emit_copy_bytes(cg, lhs_ty->size);
                break;
            }
            if (place_reg(cg, lhs) && !(lhs_ty->size < 8 && rhs.use.type != lhs_ty)) {
                emit_load_operand_to(cg, rhs.use, place_reg(cg, lhs));
                break;
            }
            if (rhs.use.kind == MIR_OP_CONST_INT && is_imm32(rhs.use.int_val) && lhs_ty && !is_fp(lhs_ty) &&
                !(lhs.field && lhs.field->bit_width) && !place_reg(cg, lhs)) {
                char buf[ADDR_SIZE];
                const char *addr = place_addr(cg, lhs, buf);
                size_t size = is_int(lhs_ty) ? lhs_ty->size : 8;
                int val = size == 1 ? (int8_t)rhs.use.int_val : size == 2 ? (int16_t)rhs.use.int_val : (int)rhs.use.int_val;
                fprintf(cg->out, "    mov%s $%d, %s\n", size == 1 ? "b" : size == 2 ? "w" : size == 4 ? "l" : "q", val, addr);
                break;
            }
            emit_load_operand(cg, rhs.use);
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_ZERO:
            emit_place_addr(cg, lhs);
            emit_zero_bytes(cg, lhs_ty->size);
            break;

        case MIR_RV_REF:
            if (rhs.ref_place.deref && cg->local_regs[rhs.ref_place.local] && !rhs.ref_place.field) {
                fprintf(cg->out, "    movq %s, %%rax\n", REG_64[cg->local_regs[rhs.ref_place.local]]);
            } else {
                char buf[ADDR_SIZE];
                fprintf(cg->out, "    leaq %s, %%rax\n", place_addr(cg, rhs.ref_place, buf));
            }
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_GLOBAL_ADDR:
            if (rhs.is_thread_local) {
                // Initial-exec: its offset from the thread pointer, from the GOT. It works for
                // one in a shared library too, and the linker shortens it for one defined here.
                fprintf(cg->out, "    movq %%fs:0, %%rax\n");
                fprintf(cg->out, "    addq %s@GOTTPOFF(%%rip), %%rax\n", rhs.global_name);
            } else if (is_weak_extern(cg, rhs.global_name)) {
                fprintf(cg->out, "    movq %s@GOTPCREL(%%rip), %%rax\n", rhs.global_name);
            } else {
                fprintf(cg->out, "    leaq %s(%%rip), %%rax\n", rhs.global_name);
            }
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_FUNC_ADDR:
            // Through the GOT: the function may be in a shared library, and C requires one
            // address for it program-wide. A label's (`&&label`, a `.L` symbol) is in this one.
            if (strncmp(rhs.global_name, ".L", 2) == 0) {
                fprintf(cg->out, "    leaq %s(%%rip), %%rax\n", rhs.global_name);
            } else {
                fprintf(cg->out, "    movq %s@GOTPCREL(%%rip), %%rax\n", rhs.global_name);
            }
            emit_store_place(cg, lhs, lhs_ty);
            break;

        case MIR_RV_VA_START:
            // System V va_list: { gp_offset, fp_offset, overflow_arg_area, reg_save_area }
            emit_load_operand(cg, rhs.va_ap);  // %rax = address of the va_list
            fprintf(cg->out, "    movl $%d, (%%rax)\n", cg->va_gp_offset);
            fprintf(cg->out, "    movl $%d, 4(%%rax)\n", cg->va_fp_offset);
            if (cg->entry_off) {
                fprintf(cg->out, "    movq %d(%%rbp), %%rdx\n", cg->entry_off);
                fprintf(cg->out, "    addq $%d, %%rdx\n", cg->va_overflow_off);
            } else {
                fprintf(cg->out, "    leaq %d(%%rbp), %%rdx\n", 16 + cg->va_overflow_off);
            }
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
                bool is_double = ft && ft->kind == HIR_TY_DOUBLE;   // One of the two is a float type
                const char *sfx = is_double ? "sd" : "ss";
                const char *ucom = is_double ? "ucomisd" : "ucomiss";

                bool is_same = lt && rt && lt->kind == rt->kind;   // No conversion, which needs both registers
                emit_load_operand(cg, rhs.binary.lhs);
                emit_convert(cg->out, lt, ft);
                if (is_same) emit_rax_to_xmm(cg->out, ft, "%xmm0");   // lhs in %xmm0
                else         fprintf(cg->out, "    pushq %%rax\n");
                emit_load_operand(cg, rhs.binary.rhs);
                emit_convert(cg->out, rt, ft);
                emit_rax_to_xmm(cg->out, ft, "%xmm1");   // rhs in %xmm1
                if (!is_same) {
                    fprintf(cg->out, "    popq %%rax\n");
                    emit_rax_to_xmm(cg->out, ft, "%xmm0");
                }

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

            emit_int_binary(cg, rhs);
            emit_store_place(cg, lhs, lhs_ty);
            break;
        }

        case MIR_RV_CALL:
            if (rhs.call.asm_info) emit_asm(cg, rhs);
            else if (rhs.call.atomic_op) emit_atomic(cg, lhs, lhs_ty, rhs);
            else emit_call(cg, lhs, lhs_ty, rhs);
            break;
    }
}

// ----------------------------------------------------------------------------
// `switch`
// ----------------------------------------------------------------------------
//
// The MIR tests the cases of a `switch` one after another, each in its own block. Here the
// whole chain becomes one dispatch: jump tables where the values are close together, and a
// binary search between them.

#define FEW_CASES 4        // At most this many are compared in turn
#define TABLE_SPREAD 4     // A table has at most this many entries per case

typedef struct {
    long long val;
    MirBlockId target;
} SwitchCase;

static int compare_cases(const void *a, const void *b) {
    long long x = ((const SwitchCase *)a)->val, y = ((const SwitchCase *)b)->val;
    return (x > y) - (x < y);
}

static void emit_jump(CodegenCtx *cg, const char *instruction, MirBlockId target) {
    fprintf(cg->out, "    %s .L_%s_bb%u\n", instruction, cg->body->name, cg->jump_to[target]);
}

// Goes on at `target`, which may be what comes next anyway
static void emit_goto(CodegenCtx *cg, MirBlockId target) {
    if (cg->jump_to[target] != cg->next_bb) emit_jump(cg, "jmp", target);
}

// Goes on at `then_bb` if the condition with `code` holds, else at `else_bb`
static void emit_branch(CodegenCtx *cg, const char *code, const char *opposite, MirBlockId then_bb, MirBlockId else_bb) {
    char jump[8];
    bool is_then_next = cg->jump_to[then_bb] == cg->next_bb;
    snprintf(jump, sizeof(jump), "j%s", is_then_next ? opposite : code);
    emit_jump(cg, jump, is_then_next ? else_bb : then_bb);
    if (!is_then_next) emit_goto(cg, else_bb);
}

// Whether `bb` ends by testing a `case`
static bool is_case_test(const MirBasicBlock *bb) {
    if (bb->terminator.kind != MIR_TERM_SWITCH_INT || !bb->terminator.switch_int.is_case || bb->stmt_count == 0) {
        return false;
    }
    const MirStmt *st = &bb->stmts[bb->stmt_count - 1];
    return st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_BINARY &&
           st->assign.rhs.binary.op == TOKEN_EQUAL_EQUAL && st->assign.rhs.binary.rhs.kind == MIR_OP_CONST_INT;
}

// The test after `bb` in its chain, or NULL. A block with more in it than the test, such as
// an inserted `free()`, is on its own.
static const MirBasicBlock *next_case_test(const MirBody *body, const MirBasicBlock *bb) {
    const MirBasicBlock *next = &body->blocks[bb->terminator.switch_int.else_bb];
    return next->stmt_count == 1 && is_case_test(next) ? next : NULL;
}

// Compares %rax with `val`; changes %rcx
static void emit_compare_const(CodegenCtx *cg, long long val) {
    if (val >= INT32_MIN && val <= INT32_MAX) {
        fprintf(cg->out, "    cmpq $%lld, %%rax\n", val);
    } else {
        fprintf(cg->out, "    movabsq $%lld, %%rcx\n", val);
        fprintf(cg->out, "    cmpq %%rcx, %%rax\n");
    }
}

// Jumps to the target of the value in %rax among the `n` cases, which are in order
static void emit_dispatch(CodegenCtx *cg, const SwitchCase *cases, int n, MirBlockId otherwise) {
    const char *name = cg->body->name;
    if (n <= FEW_CASES) {
        for (int i = 0; i < n; i++) {
            emit_compare_const(cg, cases[i].val);
            emit_jump(cg, "je", cases[i].target);
        }
        emit_jump(cg, "jmp", otherwise);
        return;
    }

    unsigned long long last = (unsigned long long)cases[n - 1].val - (unsigned long long)cases[0].val;
    int label = cg->label_count++;
    if (last / TABLE_SPREAD >= (unsigned long long)n) {
        int half = n / 2;
        emit_compare_const(cg, cases[half].val);
        fprintf(cg->out, "    jge .L_%s_switch%d\n", name, label);
        emit_dispatch(cg, cases, half, otherwise);
        fprintf(cg->out, ".L_%s_switch%d:\n", name, label);
        emit_dispatch(cg, cases + half, n - half, otherwise);
        return;
    }

    // The table holds the distance of each target from the table itself
    fprintf(cg->out, "    movabsq $%lld, %%rcx\n", cases[0].val);
    fprintf(cg->out, "    subq %%rcx, %%rax\n");
    fprintf(cg->out, "    cmpq $%llu, %%rax\n", last);
    emit_jump(cg, "ja", otherwise);
    fprintf(cg->out, "    leaq .L_%s_switch%d(%%rip), %%rcx\n", name, label);
    fprintf(cg->out, "    movslq (%%rcx,%%rax,4), %%rax\n");
    fprintf(cg->out, "    addq %%rcx, %%rax\n");
    fprintf(cg->out, "    jmp *%%rax\n");
    fprintf(cg->out, "    .pushsection .rodata\n    .balign 4\n.L_%s_switch%d:\n", name, label);
    int next = 0;
    for (unsigned long long v = 0; v <= last; v++) {
        bool is_case = (unsigned long long)cases[next].val - (unsigned long long)cases[0].val == v;
        fprintf(cg->out, "    .long .L_%s_bb%u-.L_%s_switch%d\n", name,
                cg->jump_to[is_case ? cases[next].target : otherwise], name, label);
        next += is_case;
    }
    fprintf(cg->out, "    .popsection\n");
}

// Emits the chain of case tests that starts at the end of `first`, and marks its other
// blocks in `is_done`
static void emit_switch(CodegenCtx *cg, const MirBasicBlock *first, bool *is_done) {
    int n = 0;
    for (const MirBasicBlock *bb = first; bb; bb = next_case_test(cg->body, bb)) n++;
    SwitchCase *cases = xmalloc((size_t)n * sizeof(SwitchCase));
    const MirBasicBlock *last = first;
    n = 0;
    for (const MirBasicBlock *bb = first; bb; bb = next_case_test(cg->body, bb)) {
        cases[n++] = (SwitchCase){ bb->stmts[bb->stmt_count - 1].assign.rhs.binary.rhs.int_val,
                                   bb->terminator.switch_int.then_bb };
        if (bb != first) is_done[bb - cg->body->blocks] = true;
        last = bb;
    }
    qsort(cases, (size_t)n, sizeof(SwitchCase), compare_cases);
    emit_load_operand(cg, first->stmts[first->stmt_count - 1].assign.rhs.binary.lhs);
    emit_dispatch(cg, cases, n, last->terminator.switch_int.else_bb);
    free(cases);
}

static void emit_terminator(CodegenCtx *cg, MirTerminator term) {
    switch (term.kind) {
        case MIR_TERM_NONE:
            break;
        case MIR_TERM_GOTO:
            emit_goto(cg, term.goto_target);
            break;
        case MIR_TERM_SWITCH_INT:
            if (is_x87(term.switch_int.cond.type)) {
                // Nonzero (including NaN, which compares unordered) takes the `then` branch
                emit_x87_push(cg, term.switch_int.cond);
                fprintf(cg->out, "    fldz\n");
                fprintf(cg->out, "    fucomip %%st(1), %%st\n");
                fprintf(cg->out, "    fstp %%st(0)\n");
                emit_jump(cg, "jp", term.switch_int.then_bb);
                emit_branch(cg, "ne", "e", term.switch_int.then_bb, term.switch_int.else_bb);
                break;
            }
            emit_load_operand(cg, term.switch_int.cond);
            if (is_fp(term.switch_int.cond.type)) {
                // Nonzero (including NaN, which compares unordered) takes the `then` branch
                const HirType *ft = term.switch_int.cond.type;
                emit_rax_to_xmm(cg->out, ft, "%xmm0");
                fprintf(cg->out, "    xorps %%xmm1, %%xmm1\n");
                fprintf(cg->out, "    %s %%xmm1, %%xmm0\n",
                        ft->kind == HIR_TY_DOUBLE ? "ucomisd" : "ucomiss");
                emit_jump(cg, "jp", term.switch_int.then_bb);
            } else {
                fprintf(cg->out, "    testq %%rax, %%rax\n");
            }
            emit_branch(cg, "ne", "e", term.switch_int.then_bb, term.switch_int.else_bb);
            break;
        case MIR_TERM_RETURN:
            if (term.has_return_val && is_struct(cg->body->return_type) &&
                term.return_val.kind == MIR_OP_COPY) {
                const HirType *ty = cg->body->return_type;
                bool sret = returns_in_memory(ty);
                emit_place_addr(cg, term.return_val.place);
                fprintf(cg->out, "    movq %%rcx, %%rsi\n");
                if (sret) fprintf(cg->out, "    movq %d(%%rbp), %%rcx\n", cg->sret_off);
                else      fprintf(cg->out, "    leaq %d(%%rbp), %%rcx\n", cg->scratch_off);
                emit_copy_bytes(cg, ty->size);
                // The hidden pointer is also the return value
                if (sret) fprintf(cg->out, "    movq %d(%%rbp), %%rax\n", cg->sret_off);
                else      emit_return_regs(cg, ty, true);
            } else if (term.has_return_val && is_x87(cg->body->return_type)) {
                emit_x87_push(cg, term.return_val);   // Returned in %st(0)
            } else if (term.has_return_val) {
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

// The largest alignment, 16 or more, of anything `body` keeps in its frame or passes on
// the stack
static size_t frame_alignment(const MirBody *body) {
    size_t align = 16;
    for (uint32_t i = 0; i < body->local_count; i++) {
        const HirType *ty = body->locals[i].type;
        if (ty && ty->align > align) align = ty->align;
    }
    for (uint32_t b = 0; b < body->block_count; b++) {
        for (int s = 0; s < body->blocks[b].stmt_count; s++) {
            const MirStmt *stmt = &body->blocks[b].stmts[s];
            if (stmt->kind != MIR_STMT_ASSIGN || stmt->assign.rhs.kind != MIR_RV_CALL) continue;
            for (int a = 0; a < stmt->assign.rhs.call.arg_count; a++) {
                size_t n = arg_align(stmt->assign.rhs.call.args[a].type);
                if (n > align) align = n;
            }
        }
    }
    return align;
}

// ----------------------------------------------------------------------------
// Layout of a function
// ----------------------------------------------------------------------------

static int terminator_targets(const MirTerminator *term, MirBlockId out[2]) {
    if (term->kind == MIR_TERM_GOTO) {
        out[0] = term->goto_target;
        return 1;
    }
    if (term->kind != MIR_TERM_SWITCH_INT) return 0;
    out[0] = term->switch_int.then_bb;
    out[1] = term->switch_int.else_bb;
    return 2;
}

// Finds where jumps end up when they skip blocks that only jump on, and returns which
// blocks can be reached. The caller frees both.
static bool *find_reachable(CodegenCtx *cg) {
    const MirBody *body = cg->body;
    uint32_t n = body->block_count;
    cg->jump_to = xmalloc(((size_t)n + 1) * sizeof(MirBlockId));
    for (uint32_t b = 0; b < n; b++) {
        MirBlockId to = b;
        for (uint32_t hops = 0; hops < n && body->blocks[to].stmt_count == 0 &&
                                body->blocks[to].terminator.kind == MIR_TERM_GOTO; hops++) {
            to = body->blocks[to].terminator.goto_target;
        }
        cg->jump_to[b] = to;
    }
    bool *is_reached = xcalloc((size_t)n + 1, sizeof(bool));
    MirBlockId *work = xmalloc(((size_t)n + 1) * sizeof(MirBlockId));
    uint32_t count = 0;
    is_reached[0] = true;
    work[count++] = 0;
    // A label whose address `&&label` takes keeps its block, where its symbol is
    for (int l = 0; l < body->label_addr_count; l++) {
        MirBlockId bb = body->label_blocks[l];
        if (!is_reached[bb]) {
            is_reached[bb] = true;
            work[count++] = bb;
        }
    }
    while (count > 0) {
        MirBlockId targets[2];
        int k = terminator_targets(&body->blocks[work[--count]].terminator, targets);
        while (k-- > 0) {
            MirBlockId to = cg->jump_to[targets[k]];
            if (is_reached[to]) continue;
            is_reached[to] = true;
            work[count++] = to;
        }
    }
    free(work);
    return is_reached;
}

// How a local is used. Positions count the statements of its block, then the terminator.
typedef struct {
    MirBlockId block;
    int set_at;        // The one statement that sets it
    int last_use;
    bool is_used;
    bool is_set;
    bool in_memory;
} LocalUse;

typedef struct {
    LocalUse *uses;
    MirBlockId block;
    int at;
    bool is_call;
} UseScan;

static void scan_use(UseScan *scan, MirLocalId local, MirUseKind kind) {
    LocalUse *use = &scan->uses[local];
    if (kind == MIR_USE_SET) {
        if (use->is_set || use->is_used) use->in_memory = true;
        use->is_set = true;
        use->block = scan->block;
        use->set_at = scan->at;
        use->last_use = scan->at;
        return;
    }
    use->is_used = true;
    // The result of a call is stored after the call, which changes the registers
    if (kind == MIR_USE_MEMORY || (kind == MIR_USE_POINTER_TO_STORE && scan->is_call)) use->in_memory = true;
    if (!use->is_set || use->block != scan->block) use->in_memory = true;
    use->last_use = scan->at;
}

// Keeps locals in %r8 and %r9 that are set once, used only later in the same block, and
// need not survive a call. Sets `needs_slot` for the others that are used at all.
static void assign_registers(CodegenCtx *cg, const bool *is_reached, bool *needs_slot) {
    const MirBody *body = cg->body;
    UseScan scan = { .uses = xcalloc((size_t)body->local_count + 1, sizeof(LocalUse)) };
    for (uint32_t b = 0; b < body->block_count; b++) {
        if (!is_reached[b]) continue;
        const MirBasicBlock *bb = &body->blocks[b];
        scan.block = b;
        for (scan.at = 0; scan.at < bb->stmt_count; scan.at++) {
            const MirStmt *st = &bb->stmts[scan.at];
            scan.is_call = st->kind == MIR_STMT_ASSIGN && st->assign.rhs.kind == MIR_RV_CALL;
            MirUses it = mir_stmt_uses(st);
            for (MirUse u; mir_next_use(&it, &u);) scan_use(&scan, u.local, u.kind);
        }
        scan.is_call = false;
        MirUses it = mir_terminator_uses(&bb->terminator);
        for (MirUse u; mir_next_use(&it, &u);) scan_use(&scan, u.local, u.kind);
    }
    for (uint32_t i = 0; i < body->local_count; i++) {
        needs_slot[i] = scan.uses[i].is_set || scan.uses[i].is_used || body->locals[i].is_param;
    }

    for (uint32_t b = 0; b < body->block_count; b++) {
        if (!is_reached[b]) continue;
        const MirBasicBlock *bb = &body->blocks[b];
        int next_call = 0;                // After the current statement
        int free_from[2] = { 0, 0 };      // The last use of what %r8 and %r9 hold
        for (int i = 0; i < bb->stmt_count; i++) {
            const MirStmt *st = &bb->stmts[i];
            if (st->kind != MIR_STMT_ASSIGN || st->assign.lhs.deref || st->assign.lhs.field) continue;
            MirLocalId local = st->assign.lhs.local;
            const LocalUse *use = &scan.uses[local];
            const HirType *ty = body->locals[local].type;
            if (use->in_memory || body->locals[local].is_param || (body->has_volatile && !body->locals[local].is_temp) ||
                !ty || !(is_int(ty) || is_fp(ty) || ty->kind == HIR_TY_POINTER)) continue;
            if (next_call <= i) next_call = i + 1;
            while (next_call < bb->stmt_count && !(bb->stmts[next_call].kind == MIR_STMT_ASSIGN &&
                                                   bb->stmts[next_call].assign.rhs.kind == MIR_RV_CALL)) next_call++;
            if (use->last_use > next_call) continue;
            for (int r = 0; r < 2; r++) {
                if (free_from[r] > i) continue;
                free_from[r] = use->last_use;
                cg->local_regs[local] = r ? R9 : R8;
                needs_slot[local] = false;
                break;
            }
        }
    }
    free(scan.uses);
}

// The block's last statement if it only calculates the condition the block ends with, else
// NULL. Such a comparison sets the flags for the jump directly.
static bool is_label_block(const MirBody *body, MirBlockId bb) {
    for (int l = 0; l < body->label_addr_count; l++) {
        if (body->label_blocks[l] == bb) return true;
    }
    return false;
}

// Whether `bb` emits no code: it has only the ends of locals' scopes
static bool is_empty_block(const MirBasicBlock *bb) {
    for (int s = 0; s < bb->stmt_count; s++) {
        if (bb->stmts[s].kind != MIR_STMT_STORAGE_DEAD) return false;
    }
    return true;
}

// Whether a jump to `from` ends up at block `to` with no code run on the way
static bool leads_to(const MirBody *body, MirBlockId from, MirBlockId to) {
    for (uint32_t hops = 0; hops <= body->block_count; hops++) {
        if (from == to) return true;
        const MirBasicBlock *bb = &body->blocks[from];
        if (!is_empty_block(bb) || bb->terminator.kind != MIR_TERM_GOTO) return false;
        from = bb->terminator.goto_target;
    }
    return false;
}

static MirBlockId label_block(const MirBody *body, InternedStr symbol) {
    for (int l = 0; l < body->label_addr_count; l++) {
        if (body->label_syms[l] == symbol) return body->label_blocks[l];
    }
    return UINT32_MAX;
}

// Whether `goto *p` can be one `jmp *`: each test in the chain that lower_dispatch made at
// `bb` leads straight to the label it tests for, with no `free()` or other code run on the
// way, as there may be when the jump leaves a scope. Sets `p`, which holds the address.
static bool is_direct_dispatch(const MirBody *body, const MirBasicBlock *bb, MirOperand *p) {
    const MirBasicBlock *t = bb;
    for (int i = 0; i + 1 < body->label_addr_count; i++) {
        const MirTerminator *term = &t->terminator;
        if (term->kind != MIR_TERM_SWITCH_INT || !term->switch_int.is_computed_goto || t->stmt_count < 2 ||
            (t != bb && t->stmt_count != 2)) {
            return false;
        }
        const MirStmt *addr = &t->stmts[t->stmt_count - 2], *same = &t->stmts[t->stmt_count - 1];
        if (addr->kind != MIR_STMT_ASSIGN || addr->assign.rhs.kind != MIR_RV_FUNC_ADDR ||
            same->kind != MIR_STMT_ASSIGN || same->assign.rhs.kind != MIR_RV_BINARY ||
            !leads_to(body, term->switch_int.then_bb, label_block(body, addr->assign.rhs.global_name))) {
            return false;
        }
        *p = same->assign.rhs.binary.lhs;
        t = &body->blocks[term->switch_int.else_bb];
    }
    return leads_to(body, t->id, body->label_blocks[body->label_addr_count - 1]);
}

// `goto *p` as one `jmp *` when is_direct_dispatch says so; then its tests are not emitted.
// Else false, and they are emitted one by one.
static bool emit_computed_goto(CodegenCtx *cg, const MirBasicBlock *bb, bool *is_done) {
    const MirBody *body = cg->body;
    MirOperand p;
    if (!is_direct_dispatch(body, bb, &p)) return false;
    for (int s = 0; s < bb->stmt_count - 2; s++) emit_stmt(cg, bb->stmts[s]);
    emit_load_operand(cg, p);
    fprintf(cg->out, "    jmp *%%rax\n");
    // The other tests, and the blocks between them and the labels, are left out
    const MirBasicBlock *t = bb;
    for (int i = 0; i + 1 < body->label_addr_count; i++) {
        MirBlockId then_bb = t->terminator.switch_int.then_bb;
        if (!is_label_block(body, then_bb)) is_done[then_bb] = true;
        t = &body->blocks[t->terminator.switch_int.else_bb];
        if (!is_label_block(body, t->id)) is_done[t->id] = true;
    }
    return true;
}

static const MirRvalue *find_condition(const CodegenCtx *cg, const MirBasicBlock *bb) {
    if (bb->terminator.kind != MIR_TERM_SWITCH_INT || bb->stmt_count == 0) return NULL;
    const MirStmt *st = &bb->stmts[bb->stmt_count - 1];
    MirOperand cond = bb->terminator.switch_int.cond;
    if (st->kind != MIR_STMT_ASSIGN || cond.kind != MIR_OP_COPY || !place_reg(cg, cond.place) ||
        st->assign.lhs.deref || st->assign.lhs.local != cond.place.local) return NULL;
    const MirRvalue *rhs = &st->assign.rhs;
    if (rhs->kind == MIR_RV_UNARY) {
        return rhs->unary.op == TOKEN_BANG && !is_fp(rhs->unary.operand.type) &&
               !is_x87(rhs->unary.operand.type) ? rhs : NULL;
    }
    return rhs->kind == MIR_RV_BINARY && !is_fp(rhs->binary.lhs.type) && !is_fp(rhs->binary.rhs.type) &&
           !is_x87(rhs->binary.lhs.type) && !is_x87(rhs->binary.rhs.type) &&
           compare_code(rhs->binary.op, false) ? rhs : NULL;
}

static void emit_condition(CodegenCtx *cg, const MirRvalue *rhs, const MirTerminator *term) {
    static const TokenType opposites[][2] = {
        { TOKEN_EQUAL_EQUAL, TOKEN_BANG_EQUAL }, { TOKEN_LT, TOKEN_GT_EQUAL }, { TOKEN_GT, TOKEN_LT_EQUAL }
    };
    MirBlockId then_bb = term->switch_int.then_bb, else_bb = term->switch_int.else_bb;
    if (rhs->kind == MIR_RV_UNARY) {
        emit_load_operand(cg, rhs->unary.operand);
        fprintf(cg->out, "    testq %%rax, %%rax\n");
        emit_branch(cg, "e", "ne", then_bb, else_bb);
        return;
    }
    emit_int_compare(cg, rhs);
    TokenType op = rhs->binary.op, opposite = op;
    for (int i = 0; i < 3; i++) {
        if (op == opposites[i][0]) opposite = opposites[i][1];
        if (op == opposites[i][1]) opposite = opposites[i][0];
    }
    bool uns = is_unsigned_like(rhs->binary.lhs.type);
    emit_branch(cg, compare_code(op, uns), compare_code(opposite, uns), then_bb, else_bb);
}

static void emit_function(CodegenCtx *cg, const MirBody *body) {
    // Skip forward declarations with empty bodies (e.g., `void *malloc(int size);`). A weak
    // one may be missing at link time: its address is then null.
    if (body->block_count == 0 ||
        (body->block_count == 1 && body->blocks[0].stmt_count == 0 &&
         body->blocks[0].terminator.kind == MIR_TERM_NONE)) {
        if (body->is_weak) fprintf(cg->out, "    .weak %s\n", body->link_name ? body->link_name : body->name);
        return;
    }

    cg->body = body;
    cg->local_offsets = xcalloc(body->local_count > 0 ? body->local_count : 1, sizeof(int));
    cg->local_regs = xcalloc((size_t)body->local_count + 1, sizeof(Reg));
    bool *is_reached = find_reachable(cg);
    bool *needs_slot = xcalloc((size_t)body->local_count + 1, sizeof(bool));
    assign_registers(cg, is_reached, needs_slot);

    // Assign stack offsets from %rbp for every local and parameter
    int current_offset = 0;
    size_t frame_align = frame_alignment(body);
    cg->entry_off = 0;
    if (frame_align > 16) {
        current_offset = 8;
        cg->entry_off = -8;
    }
    bool has_struct = is_struct(body->return_type);
    for (uint32_t i = 0; i < body->local_count; i++) {
        const HirType *ty = body->locals[i].type;
        if (!needs_slot[i]) continue;
        // Whole 8-byte words, so a register holding a struct's last bytes can be stored
        size_t sz = ty && ty->size > 0 ? (ty->size + 7) & ~(size_t)7 : 8;
        current_offset += (int)sz;
        if (ty && ty->align > 8) current_offset = frame_offset(current_offset, ty->align);
        cg->local_offsets[i] = -current_offset;
        has_struct = has_struct || is_struct(ty);
    }
    bool sret = returns_in_memory(body->return_type);
    if (sret) {
        current_offset += 8;
        cg->sret_off = -current_offset;
    }
    if (has_struct) {
        current_offset += 16;
        cg->scratch_off = -current_offset;
    }
    if (body->is_variadic) {
        current_offset += VA_SAVE_AREA;
        cg->va_save_off = -current_offset;
    }
    cg->frame_size = frame_offset(current_offset, frame_align);

    const char *sym = body->link_name;
    if (body->section) fprintf(cg->out, "    .section %s,\"ax\",@progbits\n", body->section);
    if (!body->is_static) fprintf(cg->out, "    .%s %s\n", body->is_weak ? "weak" : "globl", sym);
    fprintf(cg->out, "    .type %s, @function\n", sym);
    fprintf(cg->out, "%s:\n", sym);
    // The stack arguments start at `args_base`(`args_reg`)
    const char *args_reg = "%rbp";
    size_t args_base = 16;
    if (cg->entry_off) {
        // The ABI only promises 16-byte alignment. Align the stack further, then build a
        // usual frame there with a copy of the return address, so that debuggers can
        // follow it. %r10, which the ABI leaves free here, keeps the entry position.
        args_reg = "%r10";
        args_base = 0;
        fprintf(cg->out, "    leaq 8(%%rsp), %%r10\n");
        fprintf(cg->out, "    andq $-%zu, %%rsp\n", frame_align);
        fprintf(cg->out, "    pushq -8(%%r10)\n");
    }
    fprintf(cg->out, "    pushq %%rbp\n");
    fprintf(cg->out, "    movq %%rsp, %%rbp\n");
    if (cg->frame_size > 0) {
        fprintf(cg->out, "    subq $%d, %%rsp\n", cg->frame_size);
    }
    if (cg->entry_off) fprintf(cg->out, "    movq %%r10, %d(%%rbp)\n", cg->entry_off);

    // Spill incoming parameters into their stack slots: GPR and SSE registers first,
    // then stack-passed ones from the caller's frame
    int pc = body->param_count;
    HirType **ptypes = xcalloc(pc > 0 ? (size_t)pc : 1, sizeof(HirType *));
    ArgLoc *plocs = xcalloc(pc > 0 ? (size_t)pc : 1, sizeof(ArgLoc));
    for (int p = 0; p < pc; p++) ptypes[p] = body->locals[p].type;
    ArgSummary sum = classify_args(pc, NULL, ptypes, sret, plocs);
    if (sret) fprintf(cg->out, "    movq %%rdi, %d(%%rbp)\n", cg->sret_off);

    if (body->is_variadic) {
        // Save every argument register so va_arg can walk the unnamed ones
        cg->va_gp_offset = 8 * sum.gpr_used;
        cg->va_fp_offset = VA_GP_AREA + 16 * sum.sse_used;
        cg->va_overflow_off = (int)sum.stack_size;
        for (int r = 0; r < 6; r++) {
            fprintf(cg->out, "    movq %s, %d(%%rbp)\n", ARG_REGS_64[r], cg->va_save_off + 8 * r);
        }
        for (int r = 0; r < MAX_SSE_ARG_REGS; r++) {
            fprintf(cg->out, "    movsd %%xmm%d, %d(%%rbp)\n", r, cg->va_save_off + VA_GP_AREA + 16 * r);
        }
    }
    // Stack parameters second: copying a struct uses %rcx and %rsi, which carry arguments
    for (int i = 0; i < 2 * pc; i++) {
        int p = i % pc;
        if (plocs[p].on_stack != (i >= pc)) continue;
        HirType *pty = ptypes[p];
        int off = cg->local_offsets[p];
        char dst[32];
        snprintf(dst, sizeof(dst), "%d(%%rbp)", off);
        if (is_struct(pty)) {
            if (plocs[p].on_stack) {
                fprintf(cg->out, "    leaq %zu(%s), %%rsi\n", args_base + plocs[p].stack_off, args_reg);
                fprintf(cg->out, "    leaq %d(%%rbp), %%rcx\n", off);
                emit_copy_bytes(cg, pty->size);
                continue;
            }
            for (int w = 0; w < plocs[p].words; w++) {
                if (plocs[p].cls[w] == CLASS_INTEGER) {
                    fprintf(cg->out, "    movq %s, %d(%%rbp)\n", ARG_REGS_64[plocs[p].reg[w]], off + 8 * w);
                } else if (plocs[p].cls[w] == CLASS_SSE) {
                    fprintf(cg->out, "    movq %%xmm%d, %d(%%rbp)\n", plocs[p].reg[w], off + 8 * w);
                }
            }
        } else if (plocs[p].on_stack) {
            fprintf(cg->out, "    movq %zu(%s), %%rax\n", args_base + plocs[p].stack_off, args_reg);
            emit_store_rax(cg->out, pty, dst);
        } else if (plocs[p].cls[0] == CLASS_INTEGER) {
            // Only the low bytes of the register are defined, and only those are stored
            fprintf(cg->out, "    movq %s, %%rax\n", ARG_REGS_64[plocs[p].reg[0]]);
            emit_store_rax(cg->out, pty, dst);
        } else {
            fprintf(cg->out, "    %s %%xmm%d, %d(%%rbp)\n",
                    pty->kind == HIR_TY_FLOAT ? "movss" : "movsd", plocs[p].reg[0], off);
        }
    }
    free(ptypes);
    free(plocs);

    // Emit each MIR basic block in sequence. Of a `switch`, only the first test is emitted.
    bool *is_done = xcalloc((size_t)body->block_count + 1, sizeof(bool));
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        if (!is_reached[b] || is_done[b]) continue;
        bool is_switch = is_case_test(bb);
        const MirRvalue *condition = is_switch ? NULL : find_condition(cg, bb);
        cg->next_bb = b + 1;
        while (cg->next_bb < body->block_count && (!is_reached[cg->next_bb] || is_done[cg->next_bb])) cg->next_bb++;
        fprintf(cg->out, ".L_%s_bb%u:\n", body->name, bb->id);
        for (int l = 0; l < body->label_addr_count; l++) {
            if (body->label_blocks[l] == b) fprintf(cg->out, "%s:\n", body->label_syms[l]);
        }
        if (bb->terminator.kind == MIR_TERM_SWITCH_INT && bb->terminator.switch_int.is_computed_goto &&
            emit_computed_goto(cg, bb, is_done)) {
            continue;
        }
        // A `goto *p` that leads to the function's shared tests jumps through `p` itself
        MirOperand target;
        if (bb->terminator.kind == MIR_TERM_GOTO && body->label_addr_count > 0) {
            const MirBasicBlock *to = &body->blocks[cg->jump_to[bb->terminator.goto_target]];
            if (to->stmt_count == 2 && to->terminator.kind == MIR_TERM_SWITCH_INT &&
                to->terminator.switch_int.is_computed_goto && is_direct_dispatch(body, to, &target)) {
                for (int s = 0; s < bb->stmt_count; s++) emit_stmt(cg, bb->stmts[s]);
                emit_load_operand(cg, target);
                fprintf(cg->out, "    jmp *%%rax\n");
                continue;
            }
        }
        for (int s = 0; s < bb->stmt_count - (is_switch || condition); s++) {
            emit_stmt(cg, bb->stmts[s]);
        }
        if (is_switch)      emit_switch(cg, bb, is_done);
        else if (condition) emit_condition(cg, condition, &bb->terminator);
        else                emit_terminator(cg, bb->terminator);
    }
    free(is_reached);
    free(needs_slot);
    free(is_done);

    fprintf(cg->out, ".L_%s_epilogue:\n", body->name);
    if (cg->entry_off) fprintf(cg->out, "    movq %d(%%rbp), %%r10\n", cg->entry_off);
    fprintf(cg->out, "    leave\n");
    if (cg->entry_off) fprintf(cg->out, "    leaq -8(%%r10), %%rsp\n");
    fprintf(cg->out, "    ret\n");
    fprintf(cg->out, "    .size %s, .-%s\n\n", sym, sym);
    if (body->section) fprintf(cg->out, "    .text\n");
    // A constructor's address in `.init_array`, which the loader calls before `main`, and a
    // destructor's in `.fini_array`, after it. As in gcc, the linker sorts `.init_array.N`
    // by `N`, and runs `.fini_array` backwards.
    for (int k = 0; k < 2; k++) {
        if (!(k ? body->is_destructor : body->is_constructor)) continue;
        const char *section = k ? ".fini_array" : ".init_array";
        int priority = k ? body->dtor_priority : body->ctor_priority;
        if (priority >= 0) fprintf(cg->out, "    .section %s.%05d,\"aw\"\n", section, priority);
        else fprintf(cg->out, "    .section %s,\"aw\"\n", section);
        fprintf(cg->out, "    .balign 8\n    .quad %s\n    .text\n\n", sym);
    }

    free(cg->local_offsets);
    free(cg->local_regs);
    free(cg->jump_to);
}

// Emits constant `c` of global `name` and returns its size. `string_id` numbers the
// global's string literals, which go in `.rodata`.
static size_t emit_const_init(FILE *out, InternedStr name, const HirConstInit *c, int *string_id) {
    const HirType *ty = c->type;
    switch (c->kind) {
        case HIR_INIT_INT:
            switch (is_int(ty) ? ty->size : 8) {
                case 1:  fprintf(out, "    .byte %lld\n", c->int_val); return 1;
                case 2:  fprintf(out, "    .short %lld\n", c->int_val); return 2;
                case 4:  fprintf(out, "    .long %lld\n", c->int_val); return 4;
                default: fprintf(out, "    .quad %lld\n", c->int_val); return 8;
            }
        case HIR_INIT_FLOAT:
            if (ty->kind == HIR_TY_LONG_DOUBLE) {   // 10 bytes of value, then 6 of padding
                uint64_t lo, hi = 0;
                memcpy(&lo, c->ld_val.bytes, 8);
                memcpy(&hi, c->ld_val.bytes + 8, 2);
                fprintf(out, "    .quad %llu\n    .quad %llu\n", (unsigned long long)lo, (unsigned long long)hi);
                return 16;
            } else if (ty->kind == HIR_TY_FLOAT) {
                float f = (float)c->float_val;
                uint32_t bits = 0;
                memcpy(&bits, &f, sizeof(float));
                fprintf(out, "    .long %u\n", bits);
                return 4;
            } else {
                unsigned long long bits = 0;
                memcpy(&bits, &c->float_val, sizeof(double));
                fprintf(out, "    .quad %llu\n", bits);
                return 8;
            }
        case HIR_INIT_ADDR:
            fprintf(out, "    .quad %s%+lld\n", c->str_val, c->int_val);
            return 8;
        case HIR_INIT_STRING: {
            int id = (*string_id)++;
            fprintf(out, "    .quad .LG_%s_%d\n", name, id);
            fprintf(out, "    .pushsection .rodata\n");   // Back to the global's section after it
            fprintf(out, ".LG_%s_%d:\n", name, id);
            emit_string_bytes(out, c->str_val, c->str_len, true);
            fprintf(out, "    .popsection\n");
            return 8;
        }
        case HIR_INIT_CHARS: {
            size_t len = c->str_len < ty->size ? c->str_len : ty->size;
            emit_string_bytes(out, c->str_val, len, false);
            return len;
        }
    }
    return 0;
}

// A global variable: zero-filled ones go in `.bss`, the rest in `.data` (`.tbss` and
// `.tdata` for thread-local ones)
// `extern` declarations take no space here: the linker finds them elsewhere.
static void emit_global(FILE *out, const HirGlobal *g) {
    const HirType *ty = g->type;
    if (g->is_extern) {
        if (g->is_weak) fprintf(out, "    .weak %s\n", g->link_name);   // It may be missing: its address is null
        return;
    }
    if (g->section) {
        fprintf(out, "    .section %s,%s\n", g->section, g->section_flags);
    } else if (g->is_thread_local) {
        fprintf(out, g->init_count == 0 ? "    .section .tbss,\"awT\",@nobits\n" : "    .section .tdata,\"awT\",@progbits\n");
    } else {
        fprintf(out, g->init_count == 0 ? "    .bss\n" : "    .data\n");
    }
    if (!g->is_static) fprintf(out, "    .%s %s\n", g->is_weak ? "weak" : "globl", g->link_name);
    fprintf(out, "    .align %zu\n", ty->align > 0 ? ty->align : 1);
    fprintf(out, "    .type %s, @object\n", g->link_name);
    fprintf(out, "    .size %s, %zu\n", g->link_name, ty->size);
    fprintf(out, "%s:\n", g->link_name);

    size_t at = 0;
    int string_id = 0;
    for (int i = 0; i < g->init_count; i++) {
        const HirConstInit *c = &g->inits[i];
        if (c->offset > at) fprintf(out, "    .zero %zu\n", c->offset - at);
        at = c->offset + emit_const_init(out, g->link_name, c, &string_id);
    }
    if (ty->size > at) fprintf(out, "    .zero %zu\n", ty->size - at);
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
        .string_lit_count = 0,
        .globals = mir->globals,
        .global_count = mir->global_count
    };

    fprintf(out, "    .file \"cc_rust_output.c\"\n");
    fprintf(out, "    .text\n\n");

    for (int i = 0; i < mir->body_count; i++) {
        emit_function(&cg, mir->bodies[i]);
    }

    for (int i = 0; i < mir->global_count; i++) {
        emit_global(out, &mir->globals[i]);
    }

    // `alias("target")`: another symbol for the target's address
    for (int i = 0; i < mir->alias_count; i++) {
        const HirAlias *a = &mir->aliases[i];
        if (!a->is_static) fprintf(out, "    .%s %s\n", a->is_weak ? "weak" : "globl", a->name);
        fprintf(out, "    .type %s, @%s\n", a->name, a->is_function ? "function" : "object");
        fprintf(out, "    .set %s, %s\n", a->name, a->target);
    }

    // Mark stack as non-executable for modern Linux linkers (ld)
    fprintf(out, "    .section .note.GNU-stack,\"\",@progbits\n");

    fclose(out);
    return true;
}
