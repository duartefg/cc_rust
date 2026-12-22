// gcc's built-ins that <math.h> and <stdbit.h> use when the compiler is gcc: floating-point
// constants and tests, and counting and swapping bits
#include <stdio.h>
#include <string.h>

static unsigned long long bits_of(double d) {
    unsigned long long u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static unsigned float_bits(float f) {
    unsigned u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static int calls;
static double next(double d) {
    calls++;
    return d;
}

// Folded at compile time
static const double huge = __builtin_huge_val();
static const float inf_f = __builtin_inff();
static const int pop = __builtin_popcount(0xf0f0u);
_Static_assert(__builtin_clz(1) == 31 && __builtin_ctzll(1ull << 40) == 40, "folded bits");
_Static_assert(__builtin_bswap32(0x12345678u) == 0x78563412u, "folded swap");

int main(void) {
    printf("%llx %llx %llx %llx\n", bits_of(__builtin_huge_val()), bits_of(__builtin_inf()),
           bits_of(__builtin_nan("")), bits_of(__builtin_nans("")));
    printf("%llx %llx\n", bits_of(__builtin_nan("0x123")), bits_of(-__builtin_nan("7")));
    printf("%x %x %x\n", float_bits(__builtin_inff()), float_bits(__builtin_nanf("")), float_bits(__builtin_nanf("5")));
    printf("%x %d %g\n", float_bits(__builtin_huge_valf()), pop, huge + inf_f);

    volatile double values[] = { -2.0, 0.0, -0.0, 3.5, 0.0, 0.0 };
    values[4] = __builtin_nan("");
    values[5] = -__builtin_nan("");
    for (int i = 0; i < 6; i++) {
        double d = values[i];
        float f = (float)d;
        printf("signbit %d %d %d\n", __builtin_signbit(d), __builtin_signbitf(f),
               __builtin_signbit(d) == 1 || __builtin_signbit(d) == 0);
        for (int j = 0; j < 6; j++) {
            double e = values[j];
            printf("%d%d%d%d%d%d ", __builtin_isgreater(d, e), __builtin_isgreaterequal(d, e), __builtin_isless(d, e),
                   __builtin_islessequal(d, e), __builtin_islessgreater(d, e), __builtin_isunordered(d, e));
        }
        printf("\n");
    }
    printf("%d %d %d\n", __builtin_signbit(-0.0), __builtin_signbitf(-1.0f), __builtin_signbit(2.0));
    // Each operand is computed once
    calls = 0;
    int r = __builtin_islessgreater(next(1.0), next(2.0)) + __builtin_isunordered(next(1.0), 3);
    printf("%d calls=%d %d\n", r, calls, __builtin_isless(1, 2.5f));

    volatile unsigned long long words[] = { 1, 0x80, 0xf00000000000ull, 0x8000000000000000ull, 0xdeadbeefcafef00dull,
                                            0x12345678 };
    for (int i = 0; i < 6; i++) {
        unsigned long long w = words[i];
        unsigned u = (unsigned)w;
        printf("%d %d %d %d %d %d | ", __builtin_clzll(w), __builtin_ctzll(w), __builtin_popcountll(w),
               __builtin_ffsll((long long)w), __builtin_parityll(w), __builtin_clzl(w));
        if (u) printf("%d %d ", __builtin_clz(u), __builtin_ctz(u));
        printf("%d %d %d %d %d\n", __builtin_popcount(u), __builtin_ffs((int)u), __builtin_parity(u),
               __builtin_popcountl(w), __builtin_ffsl((long)w));
        printf("  %x %x %llx\n", __builtin_bswap16((unsigned short)w), __builtin_bswap32(u),
               (unsigned long long)__builtin_bswap64(w));
    }
    printf("%d %d\n", __builtin_ffs(0), __builtin_popcount(0));
    char buf[64];
    for (int i = 0; i < 64; i++) {
        __builtin_prefetch(buf + i);
        __builtin_prefetch(buf + i, 1, 0);
        buf[i] = (char)i;
    }
    printf("%d\n", buf[63]);
    return 0;
}
