// <tgmath.h>: each macro picks the function for its arguments' types
#include <tgmath.h>
#include <stdio.h>
int main(void) {
    float f = 2.0f;
    double d = 2.0;
    int i = 2;
    double complex z = 1.0 + 1.0 * I;
    float complex fz = 0.5f - 0.5f * I;
    printf("%zu %zu %zu %zu\n", sizeof(sqrt(f)), sizeof(sqrt(d)), sizeof(sqrt(i)), sizeof(sqrt(z)));
    printf("%.7g %.17g %.17g\n", sqrt(f), sqrt(d), sqrt(i));
    double complex s = sqrt(z);
    float complex e = exp(fz);
    printf("%.17g %.17g | %.7g %.7g\n", creal(s), cimag(s), creal(e), cimag(e));
    printf("%zu %zu %zu\n", sizeof(pow(f, f)), sizeof(pow(f, i)), sizeof(pow(f, z)));
    printf("%.7g %.17g %.17g\n", pow(f, f), pow(f, i), creal(pow(z, 2.0)));
    printf("%.17g %.17g %.7g\n", fabs(z), fabs(-d), fabs(-f));
    printf("%.17g %.7g %.17g\n", atan2(d, i), fmax(f, 3.0f), fma(d, d, i));
    printf("%.17g %.17g %.7g\n", carg(z), cimag(z), creal(fz));
    int n27 = 27;
    printf("%.7g %ld %.17g\n", ldexp(f, 3), lround(d * 1.5), cbrt(n27));
    int q;
    double rq = remquo(10.0, 3.0, &q);
    printf("%.17g %d\n", rq, q);
    printf("%.17g %.17g\n", creal(conj(z)), cimag(conj(z)));
    return 0;
}
