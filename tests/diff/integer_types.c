// short, long, signed and unsigned integer types, compared with gcc's output: the
// integer promotions, the usual arithmetic conversions, literal types, wraparound,
// unsigned division, shifts and comparisons, conversions to and from floating point,
// globals, parameters, struct fields and variadic arguments.
#include <stdarg.h>

int printf(const char *fmt, ...);

struct Mixed {
    char c;
    unsigned short us;
    long l;
    unsigned char uc;
    unsigned int ui;
    short s;
};

unsigned int g_uint = 4000000000u;
long g_long = -9000000000L;
unsigned long g_ulong = 18446744073709551615UL;
short g_short = -12345;
unsigned short g_ushort = 65535;
unsigned char g_uchar = 200;
long long g_llong = 1LL << 40;
unsigned g_folded = (unsigned)-1 / 3u;
long g_shifted = 1L << 62;
unsigned long g_from_double = (unsigned long)1.5e19;
double g_to_double = (double)18446744073709551615UL;
int g_cmp = -1 < 0u;
long g_div = -7L / 2;
unsigned long g_umod = 0xFFFFFFFFFFFFFFFFUL % 1000;

// Mixed integer widths through registers and the stack
long mix(char a, unsigned char b, short c, unsigned short d, int e, unsigned f,
         long g, unsigned long h) {
    return a + b + c + d + e + (long)f + g + (long)h;
}

unsigned char ret_uchar(int x) { return x; }
short ret_short(long x) { return x; }
unsigned ret_uint(long x) { return x; }

long sum_longs(int n, ...) {
    va_list ap;
    va_start(ap, n);
    long total = 0;
    for (int i = 0; i < n; i++) total += va_arg(ap, long);
    va_end(ap);
    return total;
}

unsigned long sum_mixed(int n, ...) {
    va_list ap;
    va_start(ap, n);
    unsigned long total = 0;
    for (int i = 0; i < n; i++) {
        if (i % 2 == 0) total += va_arg(ap, unsigned int);
        else total += va_arg(ap, unsigned long);
    }
    va_end(ap);
    return total;
}

int main() {
    // sizes
    printf("sizeof %lu %lu %lu %lu %lu %lu %lu\n", sizeof(short), sizeof(unsigned short),
           sizeof(long), sizeof(long long), sizeof(unsigned), sizeof(unsigned char),
           sizeof(struct Mixed));
    printf("sizeof-expr %lu %lu %lu\n", sizeof(1L), sizeof(1u), sizeof('a'));

    // literal types: decimal goes int -> long, hex also tries unsigned
    printf("lit %lu %lu %lu %lu %lu %lu\n", sizeof(2147483647), sizeof(2147483648),
           sizeof(0x7FFFFFFF), sizeof(0xFFFFFFFF), sizeof(0x100000000), sizeof(10ul));
    printf("lit-sign %d %d %d\n", 0xFFFFFFFF > 0, -1 < 0xFFFFFFFF, -2147483648 < 0);

    // unsigned wraparound
    unsigned int u = 0;
    u = u - 1;
    printf("wrap %u %u %u\n", u, u + 2, u * 3);
    unsigned char uc = 250;
    uc += 10;
    unsigned short us = 65530;
    us += 10;
    printf("wrap-narrow %d %d\n", uc, us);
    unsigned long ul = 0;
    ul--;
    printf("wrap-long %lu %lu\n", ul, ul / 2);

    // promotions: narrow unsigned types become int
    unsigned char a = 200;
    unsigned char b = 100;
    printf("promote %d %d %d\n", a + b, a * b, -a);
    unsigned short s1 = 60000;
    printf("promote-short %d %d\n", s1 * 2, ~s1);
    char sc = -5;
    printf("promote-char %d %d\n", sc * 1000, -sc);

    // usual arithmetic conversions
    int neg = -1;
    unsigned int one = 1;
    printf("conv %d %d %d\n", neg < one, neg > one, neg == 0xFFFFFFFF);
    long lneg = -1;
    printf("conv-long %d %d\n", lneg < one, (long)neg < 1L);
    unsigned long big = 10;
    printf("conv-ulong %d %lu\n", neg < big, neg + big);
    printf("conv-mixed %ld %lu %u\n", 3000000000u + 1L, (unsigned long)-1 - 1u, 5u - 10);

    // division and remainder by signedness
    int sn = -7;
    unsigned int un = 0xFFFFFFF9;
    printf("div %d %d %u %u\n", sn / 2, sn % 2, un / 2, un % 2);
    long ln = -9000000000L;
    unsigned long uln = 18000000000000000000UL;
    printf("div-long %ld %ld %lu %lu\n", ln / 7, ln % 7, uln / 7, uln % 7);

    // shifts: right shift by signedness; result has the left operand's type
    int si = -256;
    unsigned int ui = 0x80000000u;
    printf("shift %d %u %u\n", si >> 4, ui >> 4, ui << 1);
    long sl = -1L << 40;
    unsigned long ulv = 1UL << 63;
    printf("shift-long %ld %lu %ld %lu\n", sl, ulv, sl >> 36, ulv >> 60);
    printf("shift-type %lu %lu\n", sizeof(1 << 2L), sizeof(1L << 2));
    unsigned char sh = 0x81;
    sh <<= 1;
    printf("shift-narrow %d %d\n", sh, (unsigned char)0x81 << 1);
    unsigned int ush = 0xF0000000u;
    ush >>= 28;
    printf("shift-assign %u\n", ush);

    // comparisons of unsigned values
    unsigned int big_u = 3000000000u;
    unsigned int small_u = 5;
    printf("cmp %d %d %d %d\n", big_u > small_u, big_u < small_u, big_u >= big_u, small_u <= big_u);
    unsigned long big_ul = 0x8000000000000000UL;
    printf("cmp-long %d %d\n", big_ul > 1UL, big_ul < 1UL);

    // integer conversions
    long wide = 0x123456789AL;
    printf("narrow %d %d %d %u\n", (int)wide, (short)wide, (char)wide, (unsigned char)wide);
    short neg_s = -2;
    printf("widen %ld %lu %u\n", (long)neg_s, (unsigned long)neg_s, (unsigned)neg_s);
    unsigned short big_us = 65535;
    printf("widen-u %ld %d\n", (long)big_us, (int)big_us);

    // floating point
    unsigned long huge = 18446744073709551615UL;
    double hd = huge;
    float hf = huge;
    printf("u2f %.1f %.1f %.1f\n", hd, (double)hf, (double)(1UL << 63));
    unsigned long back = (unsigned long)1.8e19;
    unsigned long back_f = (unsigned long)1.5e19f;
    printf("f2u %lu %lu %lu\n", back, back_f, (unsigned long)3.9);
    unsigned int from_d = (unsigned int)4000000000.0;
    printf("f2u32 %u %d %ld\n", from_d, (unsigned char)300.0 == 44, (long)-3.5e12);
    printf("u32-to-d %.1f %.1f\n", (double)0xFFFFFFFFu, (double)(unsigned short)65535);

    // globals
    printf("globals %u %ld %lu %d %u %u %lld\n", g_uint, g_long, g_ulong, g_short,
           g_ushort, g_uchar, g_llong);
    printf("globals-folded %u %ld %lu %.1f %d %ld %lu\n", g_folded, g_shifted,
           g_from_double, g_to_double, g_cmp, g_div, g_umod);
    g_uchar++;
    g_ushort += 2;
    printf("globals-updated %u %u\n", g_uchar, g_ushort);

    // parameters and returns
    printf("mix %ld\n", mix(-1, 255, -300, 65535, -70000, 4000000000u, -5000000000L,
                            10000000000UL));
    printf("ret %d %d %u\n", ret_uchar(511), ret_short(70000), ret_uint(-1));

    // struct fields
    struct Mixed m;
    m.c = -1;
    m.us = 65535;
    m.l = -123456789012L;
    m.uc = 255;
    m.ui = 4294967295u;
    m.s = -32768;
    m.us++;
    m.uc++;
    printf("struct %d %d %ld %d %u %d\n", m.c, m.us, m.l, m.uc, m.ui, m.s);

    // pointers to the new types
    long arr[4];
    for (int i = 0; i < 4; i++) arr[i] = (long)i * 3000000000L;
    long *lp = arr;
    unsigned long idx = 2;
    printf("ptr %ld %ld %ld\n", *(lp + 3), lp[idx], arr[1]);
    unsigned short hs[3];
    unsigned short *hp = hs;
    hp[0] = 1; hp[1] = 65535; hp[2] = 7;
    printf("ptr-short %d %d\n", hp[1], *(hp + 2));

    // variadic functions
    printf("varargs %ld %lu\n", sum_longs(3, 1L, -9000000000L, 5000000000L),
           sum_mixed(4, 4000000000u, 10000000000UL, 1u, 2UL));

    // switch on narrow and unsigned values
    unsigned char key = 200;
    switch (key) {
        case 200: printf("switch-uchar 200\n"); break;
        default:  printf("switch-uchar default\n"); break;
    }
    char ckey = '\xff';
    switch (ckey) {
        case '\xff': printf("switch-char ff\n"); break;
        default:     printf("switch-char default\n"); break;
    }
    unsigned long lkey = 0xFFFFFFFFFFFFFFFFUL;
    switch (lkey) {
        case 0xFFFFFFFFFFFFFFFFUL: printf("switch-ulong max\n"); break;
        default:                   printf("switch-ulong default\n"); break;
    }

    // specifier orders
    long unsigned int lui = 7;
    unsigned long long ull = 8;
    int long il = 9;
    signed short ss = -10;
    short int si2 = -11;
    unsigned uu = 12;
    signed sg = -13;
    int const ic = 14;
    printf("specifiers %lu %llu %ld %d %d %u %d %d\n", lui, ull, il, ss, si2, uu, sg, ic);

    // char constants are ints holding the signed char value
    char hi = '\xff';
    printf("chars %d %d %d\n", hi == '\xff', '\xff', 'a' + 1);

    return (int)(g_ulong % 251);
}
