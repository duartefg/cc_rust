// Floating-point numerics: Newton iteration, series, and mixed int/double math.
int printf(const char *fmt, ...);

double sqrt_newton(double x) {
    if (x <= 0) return 0;
    double g = x;
    for (int i = 0; i < 30; i++) {
        g = (g + x / g) / 2;
    }
    return g;
}

double power(double base, int exp) {
    double r = 1;
    for (int i = 0; i < exp; i++) r *= base;
    return r;
}

double exp_series(double x) {
    double term = 1;
    double sum = 1;
    for (int n = 1; n < 25; n++) {
        term = term * x / n;
        sum += term;
    }
    return sum;
}

float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

int main() {
    printf("sqrt: %.10f %.10f %.10f\n", sqrt_newton(2), sqrt_newton(144), sqrt_newton(0.25));
    printf("pow: %.6f %.6f\n", power(1.5, 10), power(-2, 7));
    printf("exp: %.12f %.12f\n", exp_series(1), exp_series(-0.5));
    printf("lerp: %.6f %.6f\n", lerp(0, 10, 0.25f), lerp(-1, 1, 0.75f));
    double acc = 0;
    int n = 0;
    while (acc < 3.5) {
        n++;
        acc += 1.0 / n;
    }
    printf("harmonic exceeds 3.5 at n=%d (%.8f)\n", n, acc);
    int truncated = acc * 100;
    double back = truncated;
    printf("truncate: %d %.1f %d\n", truncated, back / 7, -7 / 2);
    return n % 256;
}
