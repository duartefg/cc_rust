#include "codegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    int frame_size;       // Size of the stack frame, which leaves %rsp aligned for calls
    int entry_off;        // Realigned frames: %rbp offset of the saved entry stack pointer, else 0
    int string_lit_count;
    int label_count;      // For unique local labels (e.g. va_arg branches)

    int sret_off;         // %rbp offset of the saved hidden pointer to the return value
    int scratch_off;      // %rbp offset of 16 bytes for moving a struct to or from registers

    // Variadic functions only: register save area and va_start initial values
    int va_save_off;      // %rbp offset of the 176-byte register save area
    int va_gp_offset;     // Bytes of the GPR save area used by named params (8 each)
    int va_fp_offset;     // 48 + 16 * SSE registers used by named params
    int va_overflow_off;  // Where variadic arguments start among the stack arguments
} CodegenCtx;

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

// Loads the value of `place` into %rax, extended to 64 bits by the convention above
static void emit_load_place(CodegenCtx *cg, MirPlace place, const HirType *ty) {
    emit_place_addr(cg, place);
    if (place.field && place.field->bit_width) {
        emit_load_bits(cg->out, place.field);
    } else if (ty && ty->kind == HIR_TY_ARRAY) {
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
    if (place.field && place.field->bit_width) emit_store_bits(cg->out, place.field);
    else emit_store_rax(cg->out, ty, "(%rcx)");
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
            emit_string_bytes(cg->out, op.str_val, op.str_len, true);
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

static bool is_struct(const HirType *t) {
    return t && t->kind == HIR_TY_STRUCT;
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
    return is_struct(t) && t->struct_def->align > 8 ? t->struct_def->align : 8;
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
    if (is_struct(op.type) && op.kind == MIR_OP_COPY) {
        emit_place_addr(cg, op.place);
        fprintf(cg->out, "    movq %%rcx, %%rsi\n");
        fprintf(cg->out, "    leaq %zu(%%rsp), %%rcx\n", off);
        emit_copy_bytes(cg, op.type->size);
    } else {
        emit_load_operand(cg, op);
        fprintf(cg->out, "    movq %%rax, %zu(%%rsp)\n", off);
    }
}

static void emit_call(CodegenCtx *cg, MirPlace lhs, const HirType *lhs_ty, MirRvalue rhs) {
    int argc = rhs.call.arg_count;
    ArgLoc *locs = calloc(argc > 0 ? (size_t)argc : 1, sizeof(ArgLoc));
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
        fprintf(cg->out, "    movq %d(%%rbp), %%r11\n", cg->local_offsets[rhs.call.callee]);
        fprintf(cg->out, "    call *%%r11\n");
    } else {
        fprintf(cg->out, "    call %s@PLT\n", rhs.call.link_name ? rhs.call.link_name : rhs.call.func_name);
    }
    if (area > 0) fprintf(cg->out, "    addq $%zu, %%rsp\n", area);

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

        case MIR_RV_ZERO:
            emit_place_addr(cg, lhs);
            emit_zero_bytes(cg, lhs_ty->size);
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

        case MIR_RV_FUNC_ADDR:
            // Through the GOT: the function may be in a shared library, and C requires one
            // address for it program-wide
            fprintf(cg->out, "    movq %s@GOTPCREL(%%rip), %%rax\n", rhs.global_name);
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

            if (rhs.binary.op == TOKEN_MINUS && is_address(lt) && is_address(rt)) {
                // `p - q` counts elements
                size_t size = lt->kind == HIR_TY_ARRAY ? lt->array.elem->size : lt->pointee->size;
                fprintf(cg->out, "    subq %%rsi, %%rax\n");
                if (size > 1) {
                    fprintf(cg->out, "    movq $%zu, %%rsi\n", size);
                    fprintf(cg->out, "    cqto\n");
                    fprintf(cg->out, "    idivq %%rsi\n");
                }
                emit_store_place(cg, lhs, lhs_ty);
                break;
            }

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

        case MIR_RV_CALL:
            emit_call(cg, lhs, lhs_ty, rhs);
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
            fprintf(cg->out, "    je .L_%s_bb%u\n", name, cases[i].target);
        }
        fprintf(cg->out, "    jmp .L_%s_bb%u\n", name, otherwise);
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
    fprintf(cg->out, "    ja .L_%s_bb%u\n", name, otherwise);
    fprintf(cg->out, "    leaq .L_%s_switch%d(%%rip), %%rcx\n", name, label);
    fprintf(cg->out, "    movslq (%%rcx,%%rax,4), %%rax\n");
    fprintf(cg->out, "    addq %%rcx, %%rax\n");
    fprintf(cg->out, "    jmp *%%rax\n");
    fprintf(cg->out, "    .section .rodata\n    .balign 4\n.L_%s_switch%d:\n", name, label);
    int next = 0;
    for (unsigned long long v = 0; v <= last; v++) {
        bool is_case = (unsigned long long)cases[next].val - (unsigned long long)cases[0].val == v;
        fprintf(cg->out, "    .long .L_%s_bb%u-.L_%s_switch%d\n", name,
                is_case ? cases[next].target : otherwise, name, label);
        next += is_case;
    }
    fprintf(cg->out, "    .text\n");
}

// Emits the chain of case tests that starts at the end of `first`, and marks its other
// blocks in `is_done`
static void emit_switch(CodegenCtx *cg, const MirBasicBlock *first, bool *is_done) {
    int n = 0;
    for (const MirBasicBlock *bb = first; bb; bb = next_case_test(cg->body, bb)) n++;
    SwitchCase *cases = malloc((size_t)n * sizeof(SwitchCase));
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
    size_t frame_align = frame_alignment(body);
    cg->entry_off = 0;
    if (frame_align > 16) {
        current_offset = 8;
        cg->entry_off = -8;
    }
    bool has_struct = is_struct(body->return_type);
    for (uint32_t i = 0; i < body->local_count; i++) {
        const HirType *ty = body->locals[i].type;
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
    if (!body->is_static) fprintf(cg->out, "    .globl %s\n", sym);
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
    HirType **ptypes = calloc(pc > 0 ? (size_t)pc : 1, sizeof(HirType *));
    ArgLoc *plocs = calloc(pc > 0 ? (size_t)pc : 1, sizeof(ArgLoc));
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

    // Emit each MIR basic block in sequence
    bool *is_done = calloc((size_t)body->block_count + 1, sizeof(bool));   // Part of a `switch` before
    for (uint32_t b = 0; b < body->block_count; b++) {
        const MirBasicBlock *bb = &body->blocks[b];
        if (is_done[b]) continue;
        bool is_switch = is_case_test(bb);
        fprintf(cg->out, ".L_%s_bb%u:\n", body->name, bb->id);
        for (int s = 0; s < bb->stmt_count - is_switch; s++) {
            emit_stmt(cg, bb->stmts[s]);
        }
        if (is_switch) emit_switch(cg, bb, is_done);
        else           emit_terminator(cg, bb->terminator);
    }
    free(is_done);

    fprintf(cg->out, ".L_%s_epilogue:\n", body->name);
    if (cg->entry_off) fprintf(cg->out, "    movq %d(%%rbp), %%r10\n", cg->entry_off);
    fprintf(cg->out, "    leave\n");
    if (cg->entry_off) fprintf(cg->out, "    leaq -8(%%r10), %%rsp\n");
    fprintf(cg->out, "    ret\n");
    fprintf(cg->out, "    .size %s, .-%s\n\n", sym, sym);

    free(cg->local_offsets);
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
            if (ty->kind == HIR_TY_FLOAT) {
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
            fprintf(out, "    .section .rodata\n");
            fprintf(out, ".LG_%s_%d:\n", name, id);
            emit_string_bytes(out, c->str_val, c->str_len, true);
            fprintf(out, "    .data\n");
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

// A global variable: zero-filled ones go in `.bss`, the rest in `.data`
// `extern` declarations take no space here: the linker finds them elsewhere.
static void emit_global(FILE *out, const HirGlobal *g) {
    const HirType *ty = g->type;
    if (g->is_extern) return;
    fprintf(out, g->init_count == 0 ? "    .bss\n" : "    .data\n");
    if (!g->is_static) fprintf(out, "    .globl %s\n", g->link_name);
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
