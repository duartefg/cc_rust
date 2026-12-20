// Compiled by gcc and linked with tests/float_abi.c (cc_rust): exits nonzero on
// any floating-point ABI mismatch between the two compilers.
#include <stdio.h>

double fa_sum10(double a, double b, int i, double c, double d, double e,
                double f, double g, int j, double h, double k, double l);
float fa_scale(float x, int n, double y);
int fa_less(double a, double b);
double fa_call_gcc(void);
double fa_vpairs(int n, ...);

double gc_mix(int a, double b, float c, int d, double e, double f, double g,
              double h, double i, double j, float k, double l, char m) {
    return a + b + c + d + e + f + g + h + i + j + k + l + m;
}

static int failures = 0;

static void expect(const char *what, double got, double want) {
    if (got != want) {
        printf("FAIL: %s = %g, expected %g\n", what, got, want);
        failures++;
    }
}

int main(void) {
    expect("fa_sum10", fa_sum10(1, 2, 100, 3, 4, 5, 6, 7, 1000, 8, 9, 10), 1155);
    expect("fa_scale", fa_scale(1.5f, 4, 0.25), 6.25);
    expect("fa_less(1,2)", fa_less(1, 2), 1);
    expect("fa_less(2,1)", fa_less(2, 1), 0);
    expect("fa_call_gcc", fa_call_gcc(), 34.875);
    expect("fa_vpairs", fa_vpairs(9, 1, 0.5, 2, 0.5, 3, 0.5, 4, 0.5, 5, 0.5,
                                  6, 0.5, 7, 0.5, 8, 0.5, 9, 0.5), 22.5);
    return failures != 0;
}
