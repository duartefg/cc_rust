// Compiled by cc_rust and linked with the gcc-built tests/float_abi_check.c, so
// float/double argument and return passing must match the System V ABI both ways.

// Defined in float_abi_check.c (gcc): 10 fp args (two on the stack) mixed with ints
double gc_mix(int a, double b, float c, int d, double e, double f, double g,
              double h, double i, double j, float k, double l, char m);

double fa_sum10(double a, double b, int i, double c, double d, double e,
                double f, double g, int j, double h, double k, double l) {
    return a + b + c + d + e + f + g + h + k + l + i + j;
}

float fa_scale(float x, int n, double y) {
    return x * n + y;
}

int fa_less(double a, double b) {
    return a < b;
}

double fa_call_gcc() {
    return gc_mix(1, 0.5, 0.25f, 2, 1, 2, 3, 4, 5, 6, 0.125f, 7, 3);
}
