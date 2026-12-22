// Vector types (`vector_size(N)`) and 128-bit integers (`__int128`,
// `mode(TI)`) can be declared: typedefs, struct members and pointers, with gcc's sizes,
// alignments and layout, as glibc's <link.h>, libyuv and libtommath declare them for gcc.
// Their bytes can be reached through pointers.
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>

typedef float La_xmm __attribute__((__vector_size__(16)));
typedef float La_ymm __attribute__((__vector_size__(32)));
typedef double La_v2df __attribute__((__vector_size__(16)));
typedef int16_t __attribute__((vector_size(16))) vec16;
typedef const uint8_t __attribute__((vector_size(32))) cuvec8;
typedef unsigned long private_word __attribute__((mode(TI)));
typedef long signed_word __attribute__((mode(TI)));
typedef __int128 i128;
typedef unsigned __int128 u128;
typedef __uint128_t u128_gcc;   // gcc's names for them
typedef __int128_t i128_gcc;

struct Regs {
    char tag;
    La_xmm xmm[2];
    La_ymm ymm;
    u128 wide;
    short tail;
};

struct Holder {
    int n;
    vec16 v;
};

_Static_assert(sizeof(La_xmm) == 16 && _Alignof(La_xmm) == 16, "xmm");
_Static_assert(sizeof(La_ymm) == 32, "ymm");
_Static_assert(sizeof(private_word) == 16 && _Alignof(i128) == 16, "int128");
_Static_assert(sizeof(cuvec8) == 32, "others");

static void dump(const void *p, size_t n) {
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) printf("%02x", b[i]);
    printf("\n");
}

int main(void) {
    printf("%zu %zu %zu %zu %zu\n", sizeof(struct Regs), offsetof(struct Regs, xmm), offsetof(struct Regs, ymm),
           offsetof(struct Regs, wide), offsetof(struct Regs, tail));
    printf("%zu %zu %zu\n", sizeof(La_v2df), sizeof(struct Holder), _Alignof(struct Holder));
    printf("%d %d %d\n", _Generic((La_xmm *)0, La_v2df *: 1, La_xmm *: 3, default: 2), _Generic((u128 *)0, private_word *: 1, default: 2),
           _Generic((u128_gcc *)0, i128_gcc *: 1, u128 *: 3, default: 2));

    static struct Regs regs;
    float values[4] = { 1.0f, 2.5f, -3.0f, 4.0f };
    memcpy(&regs.xmm[1], values, sizeof(values));
    La_xmm *slot = &regs.xmm[1];
    float back[4];
    memcpy(back, slot, sizeof(back));
    printf("%g %g %g %g\n", back[0], back[1], back[2], back[3]);
    unsigned long long halves[2] = { 0x0123456789abcdefull, 1 };
    memcpy(&regs.wide, halves, sizeof(halves));
    dump(&regs.wide, sizeof(regs.wide));
    La_xmm *next = slot + 1;
    printf("%d\n", (int)((char *)next - (char *)slot));
    return 0;
}
