// Floating-point codegen: SSE arithmetic, comparisons (incl. NaN), conversions,
// and System V argument/return passing in %xmm registers.
int printf(const char *fmt, double a, double b, double c);

struct Point {
    double x;
    float y;
    int tag;
};

double add3(double a, int b, double c) {
    return a + b + c;
}

float half(float f) {
    return f / 2;
}

// 10 double params: %xmm0-7 plus two on the stack, interleaved with int params
double sum10(double a, double b, int i, double c, double d, double e,
             double f, double g, int j, double h, double k, double l) {
    return a + b + c + d + e + f + g + h + k + l + i + j;
}

int to_int(double d) {
    return d;
}

int main() {
    double a = 1.5;
    double b = 2.25;
    float f = 0.1f;

    // Arithmetic and mixed int/double
    printf("arith %g %g %g\n", a + b, a - b, a * b / 3);
    printf("mixed %g %g %g\n", a + 1, 7 / 2.0, 10 - b);
    printf("float %g %g %g\n", f * 3, half(5.0f), f + a);

    // Comparisons, including NaN which is unordered
    double zero = 0.0;
    double nan = zero / zero;
    int cmp = (a < b) + 2 * (a > b) + 4 * (a <= 1.5) + 8 * (b >= 3) + 16 * (a == 1.5) + 32 * (a != a);
    int ncmp = (nan < 1) + (nan > 1) + (nan == nan) + 2 * (nan != nan);
    printf("cmp %g %g %g\n", cmp, ncmp, 0);

    // Negation, logical not, truthiness of a double condition
    double neg = -a;
    int nots = !zero + 2 * !a;
    int truthy = 0;
    if (b) { truthy = truthy + 1; }
    if (zero) { truthy = truthy + 10; }
    if (a > 1 && b < 3) { truthy = truthy + 100; }
    if (zero || nan) { truthy = truthy + 1000; }
    printf("unary %g %g %g\n", neg, nots, truthy);

    // Conversions truncate toward zero
    int t1 = to_int(-2.7);
    int t2 = 9.99;
    char c = 65.9;
    double from_int = t1;
    printf("conv %g %g %g\n", t1 * 10 + t2, c, from_int);

    // Compound assignment and increment
    int i = 3;
    i += 0.75;
    i *= 1.5;
    double d = 1;
    d += i;
    d *= 2;
    d -= 0.5;
    d /= 4;
    d++;
    float g = 1.25f;
    g += 2;
    printf("compound %g %g %g\n", i, d, g);

    // Arguments and returns in xmm registers, including stack-passed doubles
    double s = sum10(1, 2, 100, 3, 4, 5, 6, 7, 1000, 8, 9, 10);
    printf("calls %g %g %g\n", add3(0.5, 2, 0.25), s, half(f));

    // Struct fields of floating type
    struct Point p;
    p.x = 3.5;
    p.y = 0.5f;
    p.tag = 7;
    printf("struct %g %g %g\n", p.x * 2, p.y + p.x, p.tag);

    // Loop accumulating a float sum
    double acc = 0;
    for (int k = 1; k <= 4; k++) {
        acc += 1.0 / k;
    }
    printf("loop %.6f %g %g\n", acc, acc > 2.08, acc < 2.09);
    return 0;
}
