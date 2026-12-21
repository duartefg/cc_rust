// _Complex: arithmetic, conversions, constants in globals, __real__/__imag__, CMPLX,
// and <complex.h>'s functions, which take and return complex values in registers
#include <complex.h>
#include <stdio.h>

static double complex g1 = 1.0 + 2.0 * I;
static float complex g2 = 3.0f - 1.5fi;
static double complex g3 = CMPLX(0.5, -0.25);
static const double complex g4 = (1.0 + 2.0i) * (3.0 - 1.0i) / 2.0;
struct S { int n; double complex z; float w; } gs = { 7, 2.5 + 1.0i, 4.0f };

static void show(const char *what, double complex z) { printf("%s = %g %+gi\n", what, creal(z), cimag(z)); }
static double complex twice(double complex z) { return 2 * z; }
static float complex fswap(float complex z) { return cimagf(z) + crealf(z) * I; }

int main(void) {
    double complex a = 1.5 - 2.0 * I, b = -0.5 + 4.0 * I;
    show("g1", g1); show("g2", g2); show("g3", g3); show("g4", g4); show("gs.z", gs.z);
    printf("gs %d %g\n", gs.n, gs.w);
    show("a+b", a + b); show("a-b", a - b); show("a*b", a * b); show("a/b", a / b);
    show("2-a", 2 - a); show("a*3", a * 3); show("3/a", 3 / a); show("a/4", a / 4);
    show("-a", -a); show("~a", ~a); show("conj", conj(a));
    printf("eq %d %d %d %d\n", a == a, a == b, a != b, a == 1.5 - 2.0i);
    printf("bool %d %d %d\n", !a, !(a - a), (_Bool)(0.0 * I));
    if (a) puts("a is true");
    double r = a;              // Drops the imaginary part
    int n = (int)(b * 2);
    printf("r %g n %d re %g im %g\n", r, n, __real__ a, __imag__ b);
    __real__ a = 10;
    __imag__ a += 1;
    show("a", a);
    a += b; show("a+=b", a);
    a *= 2; show("a*=2", a);
    a /= b; show("a/=b", a);
    a -= 1; show("a-=1", a);
    double x = 2;
    x += a;  printf("x %g\n", x);
    float complex f = 1.0f + 1.0fi;
    f *= a; show("f*=a", f);
    f = fswap(f); show("fswap", f);
    show("twice", twice(b));
    show("cexp", cexp(I * 3.14159265358979323846));
    printf("cabs %g carg %g\n", cabs(3 + 4 * I), carg(I));
    show("csqrt", csqrt(-4));
    double complex base = 1 + I;
    show("cpow", cpow(base, 2));
    printf("sizes %zu %zu %zu\n", sizeof(float complex), sizeof(double complex), sizeof(long double complex));
    double complex arr[3] = { 1, I, 1 + I };
    for (int i = 0; i < 3; i++) show("arr", arr[i] * arr[(i + 1) % 3]);
    double complex z = 0;
    for (int i = 0; i < 5; i++) z = z * z + (0.25 + 0.5 * I);
    show("iter", z);
    show("cond", a == a ? a : b);
    printf("%d\n", _Generic(f, float complex: 1, double complex: 2, default: 3) + _Generic(1.0i, double complex: 10, default: 0));
    return 0;
}
