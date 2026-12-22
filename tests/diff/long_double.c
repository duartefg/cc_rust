// `long double`: x87 extended precision in arithmetic, conversions, constants, globals,
// structs, arguments, results and `...`
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include <float.h>

static long double third = 1.0L / 3;
long double table[3] = { 1.5L, -2, 0.1 };
struct Mixed { char tag; long double v; int n; };
struct Mixed mixed = { 'm', 2.75L, 7 };

static long double add3(long double a, double b, long double c) { return a + b + c; }
static long double scale(struct Mixed m, int k) { return m.v * k + m.n; }
static struct Mixed make(long double v) { struct Mixed m = { 'x', v * 2, 3 }; return m; }

struct Holder { char tag; long double w; };
union Overlap { long double wide; unsigned char bytes[16]; };
static const long double folded = 2.0L * 3 / 7 + (long double)(1ULL << 63);
static long double (*pick)(long double, double, long double) = add3;

static long double sum_va(int n, ...) {
    va_list ap;
    va_start(ap, n);
    long double s = 0;
    for (int i = 0; i < n; i++) s += va_arg(ap, long double);
    va_end(ap);
    return s;
}

int main(void) {
    long double x = 1.0L / 3.0L;
    double d = 1.0 / 3.0;
    printf("x      %.21Lg\n", x);
    printf("third  %.21Lg\n", third);
    printf("d      %.21Lg\n", (long double)d);
    printf("diff   %Lg\n", x - d);
    printf("table  %Lg %Lg %.20Lg\n", table[0], table[1], table[2]);
    printf("mixed  %c %Lg %d\n", mixed.tag, mixed.v, mixed.n);
    printf("add3   %.20Lg\n", add3(x, d, 1e-30L));
    printf("scale  %Lg\n", scale(mixed, 4));
    struct Mixed m = make(x);
    printf("make   %c %.20Lg %d\n", m.tag, m.v, m.n);
    printf("sum_va %.20Lg\n", sum_va(4, 1.0L, x, (long double)d, 0.25L));
    long double big = 18446744073709551615.0L;
    unsigned long u = (unsigned long)big;
    long l = (long)-x * 1e18L;
    int i = (int)(x * 100);
    printf("conv   %lu %ld %d %d\n", u, l, i, (int)(-2.7L));
    printf("from   %Lg %Lg %.20Lg\n", (long double)u, (long double)-5, (long double)0xfffffffffffffffful);
    float f = x;
    printf("float  %.10g %.17g\n", f, (double)x);
    printf("cmp    %d %d %d %d %d %d\n", x < d, x > d, x == x, x != d, x <= third, x >= 1);
    long double nan = __builtin_nanl(""), inf = __builtin_infl();
    printf("nan    %d %d %d %d %Lg %Lg\n", nan == nan, nan != nan, nan < 1, !nan, inf, -inf);
    printf("bool   %d %d %d\n", (_Bool)x, (_Bool)0.0L, !x);
    if (x) printf("x is true\n");
    long double acc = 1;
    for (int k = 0; k < 64; k++) acc *= 2;
    acc += 1;
    printf("2^64+1 %.0Lf\n", acc);
    acc -= 1; acc /= 3; acc++;
    printf("ops    %.10Lf\n", acc);
    printf("math   %.18Lg %.18Lg %.18Lg\n", sqrtl(2.0L), fabsl(-3.5L), powl(2.0L, 0.5L));
    printf("limits %Lg %Lg %d %d\n", LDBL_MAX, LDBL_EPSILON, LDBL_MANT_DIG, (int)sizeof(long double));
    printf("sign   %d %d %d %d\n", signbit(-x) != 0, signbit(x) != 0, isnan(nan) != 0, isinf(inf) != 0);
    long double arr[4];
    for (int k = 0; k < 4; k++) arr[k] = k * 0.5L;
    long double *p = arr + 2;
    *p += 10;
    printf("arr    %Lg %Lg %Lg\n", arr[1], arr[2], p[1]);
    __int128 w = (__int128)(x * 1e30L);
    printf("int128 %Lg %.0Lf\n", (long double)w, (long double)((unsigned __int128)1 << 100));
    char buf[64];
    snprintf(buf, sizeof buf, "%.25Le", 1e-4000L);
    printf("tiny   %s\n", buf);
    // Results not used: each leaves nothing on the x87 stack, which holds only 8
    for (int k = 0; k < 20; k++) add3(k, k, k);
    printf("after  %.10Lg\n", pick(1, 2, 3) * 2);
    int n = 7;
    n += 0.75L;
    n *= 1.5L;
    long double step = 0.5L;
    step++;
    ++step;
    step--;
    step -= n;
    step /= 4;
    printf("assign %d %Lg\n", n, step);
    static long double kept = 5;
    kept *= 3;
    printf("static %Lg %.20Lg\n", kept, folded);
    union Overlap o = { -0.0L };
    printf("bytes  %02x %02x %zu %zu\n", o.bytes[9], o.bytes[0], sizeof(struct Holder), _Alignof(long double));
    printf("hex    %La %La\n", 1.0L / 3, -0.0L);
    printf("lit    %Lf %Lg\n", 3.25L, (long double)(n > 3));
    long double cond = x > 0 ? x : -x;
    printf("cond   %.5Lf\n", cond);
    return 0;
}
