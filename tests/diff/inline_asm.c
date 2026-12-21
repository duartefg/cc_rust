// Inline `__asm__` with outputs, inputs and clobbers: registers named or picked, memory,
// constants, `"0"` matching, `+`, size modifiers, `[name]`s, `%=`, and basic asm. Also
// `<linux/swab.h>`, whose byte swaps are written in assembly.
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <linux/swab.h>
static inline uint32_t swap32(uint32_t v) {
    __asm__("bswapl %0" : "=r" (v) : "0" (v));
    return v;
}
static inline uint64_t swap64(uint64_t v) {
    __asm__ __volatile__("bswapq %0" : "+r" (v));
    return v;
}
static inline unsigned short swap16(unsigned short v) {
    __asm__("rorw $8, %w0" : "+r" (v));
    return v;
}
static int add(int a, int b) {
    int r;
    __asm__("movl %1, %0\n\taddl %2, %0" : "=&r" (r) : "r" (a), "r" (b));
    return r;
}
static int named(int x) {
    int out;
    __asm__("leal 1(%q[in], %q[in], 2), %[out]" : [out] "=r" (out) : [in] "r" ((long)x));
    return out;
}
static void cpuid0(unsigned *a, unsigned *b, unsigned *c, unsigned *d) {
    __asm__ volatile("cpuid" : "=a" (*a), "=b" (*b), "=c" (*c), "=d" (*d) : "0" (0));
}
static long mem_add(long *p, long v) {
    __asm__("addq %1, %0" : "+m" (*p) : "r" (v) : "cc", "memory");
    return *p;
}
static unsigned long shl_const(unsigned long v) {
    __asm__("shlq $%c1, %0" : "+r" (v) : "i" (4));
    return v;
}
static int imm_add(int v) {
    __asm__("addl %1, %0" : "+r" (v) : "ri" (100));
    return v;
}
static unsigned char low_byte(unsigned v) {
    unsigned char b;
    __asm__("movb %b1, %0" : "=q" (b) : "q" (v));
    return b;
}
static unsigned high_byte(unsigned v) {
    unsigned r = v;
    __asm__("movzbl %h0, %0" : "+a" (r));
    return r;
}
static int count_loop(int n) {
    int c = 0;
    __asm__("testl %1, %1\n\tjz 2f\n.Lloop%=:\n\tincl %0\n\tdecl %1\n\tjnz .Lloop%=\n2:" : "+r" (c), "+r" (n) : : "cc");
    return c;
}
static int clobbers(int v) {
    __asm__("movl %0, %%ebx\n\tmovl %%ebx, %%r12d\n\taddl %%r12d, %0" : "+r" (v) : : "rbx", "r12");
    return v;
}
static const char *ptr_through(const char *s) {
    const char *r;
    __asm__("movq %1, %0" : "=r" (r) : "r" (s));
    return r;
}
static int asm_outputs(void) {
    int x = 5;
    int *p = NULL;
    __asm__("movq %1, %0" : "=r" (p) : "r" (&x));   // `p` is not null after it
    char *buf = malloc(8);
    if (!buf) return 1;
    __asm__("" : "+r" (buf));                        // Still owned, and freed below
    buf[0] = (char)*p;
    int set;
    __asm__("movl $3, %0" : "=r" (set));             // Sets `set`
    int r = buf[0] + set + (int)__builtin_constant_p(set) + (int)__builtin_constant_p(4) * 10;
    free(buf);
    return r;
}

int main(void) {
    unsigned a, b, c, d;
    cpuid0(&a, &b, &c, &d);
    char vendor[13];
    for (int i = 0; i < 4; i++) { vendor[i] = (char)(b >> 8 * i); vendor[4 + i] = (char)(d >> 8 * i); vendor[8 + i] = (char)(c >> 8 * i); }
    vendor[12] = 0;
    long m = 40;
    __asm__("nop");
    __asm__ volatile ("" ::: "memory");
    printf("%x %lx %x %d %d %d\n", swap32(0x11223344), (unsigned long)swap64(0x0102030405060708ULL), swap16(0xabcd), add(20, 22), named(5), a > 0);
    printf("%ld %lu %d %u %u %d %d %s %d\n", mem_add(&m, 2), shl_const(3), imm_add(1), low_byte(0x1234), high_byte(0x1234), count_loop(7), clobbers(21), ptr_through("ok"), vendor[0] != 0);
    printf("%d %x\n", asm_outputs(), __swab32(0x11223344));
    return 0;
}
