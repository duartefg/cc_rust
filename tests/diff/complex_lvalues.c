// Complex values in globals, struct members, arrays and through pointers; passing and
// returning them in structs and through function pointers; infinities and NaNs
#include <complex.h>
#include <stdio.h>
#include <stdlib.h>

struct Wave { int id; double complex amp; float complex phase[2]; };
static double complex total = 1.0;
static struct Wave waves[2] = { { 1, 2.0 + 1.0i, { 1.0f, 1.0fi } }, { 2, -1.0, { 0.5f + 0.5fi, 2.0f } } };

static void show(const char *what, double complex z) { printf("%-10s %.17g %+.17gi\n", what, creal(z), cimag(z)); }
static struct Wave scaled(struct Wave w, double k) { w.amp *= k; w.phase[1] *= (float)k; return w; }
static double complex apply(double complex (*f)(double complex), double complex z) { return f(z); }
static double complex sq(double complex z) { return z * z; }
static float complex fmul(float complex a, float complex b, float k) { return a * b * k; }

int main(void) {
    struct Wave *p = &waves[1];
    total *= 3;
    total += 2.0i;
    show("total", total);
    p->amp -= 0.5i;
    p->phase[0] *= p->phase[1];
    show("p->amp", p->amp);
    show("phase0", p->phase[0]);
    double complex *zs = malloc(3 * sizeof *zs);
    if (!zs) return 1;
    for (int i = 0; i < 3; i++) zs[i] = i + (i * 0.5) * I;
    zs[2] /= zs[1];
    zs[0] = zs[1] - zs[2];
    for (int i = 0; i < 3; i++) show("zs", zs[i]);
    free(zs);
    struct Wave w = scaled(waves[0], 2.5);
    show("w.amp", w.amp);
    show("w.ph1", w.phase[1]);
    show("apply", apply(sq, 1.0 - 3.0i));
    show("fmul", fmul(1.0f + 2.0fi, 3.0f - 1.0fi, 0.5f));
    float complex fc = waves[0].phase[1];
    double complex dc = fc;
    fc = dc * 1e-3;
    show("fc", fc);
    double nan = 0.0 / 0.0, inf = 1.0 / 0.0;
    show("inf*z", (inf + 1.0i) * (1.0 + 1.0i));
    show("z/0", (1.0 + 1.0i) / (0.0 + 0.0i));
    show("nan", nan * (1.0 + 1.0i));
    double complex c = 0.5;
    int steps = 0;
    while (cabs(c) < 2 && steps < 50) { c = c * c + (-0.75 + 0.1i); steps++; }
    printf("steps %d\n", steps);
    unsigned u = 7;
    double complex mix = u + 1.0i;
    mix /= u;
    show("mix", mix);
    char str[8] = "ab";
    show("chars", str[0] * (1.0 + 1.0i) - str[1]);
    return 0;
}
