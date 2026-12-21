// Complex values in initializers: designated, with braces left out, in a static local, and
// __real__ in a constant; ?: with a real arm, and complex conditions
#include <complex.h>
#include <stdio.h>
struct P { double complex z; int n; };
static struct P ps[2] = { [1] = { .z = 2.0i, .n = 3 }, [0] = { 1.0, 2 } };
static struct P elided = { 4.0, 5 };
static double re_const = __real__ (3.0 + 4.0i) * 2;
int next(void) {
    static double complex acc = 1.0i;
    acc *= 1.0i;
    return (int)cimag(acc) * 10 + (int)creal(acc);
}
int main(void) {
    for (int i = 0; i < 4; i++) printf("%d ", next());
    printf("\n%g %g %d | %g %g %d | %g %d | %g\n", creal(ps[0].z), cimag(ps[0].z), ps[0].n, creal(ps[1].z),
           cimag(ps[1].z), ps[1].n, creal(elided.z), elided.n, re_const);
    int k = 2;
    double complex z = k > 1 ? 1.0i : 0;
    double complex y = k > 5 ? z : 0.5;
    printf("%g %g %g\n", cimag(z), creal(y), cimag(y));
    if (z != 1.0i) puts("wrong"); else puts("eq");
    while (z) z -= 1.0i;
    printf("%d\n", z == 0);
    return 0;
}
