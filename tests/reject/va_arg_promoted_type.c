// expect-error: `char` is promoted to `int` when passed through `...`; use `va_arg(ap, int)`
// expect-error: `float` is promoted to `double` when passed through `...`; use `va_arg(ap, double)`
double f(int n, ...) {
    va_list ap;
    va_start(ap, n);
    char c = va_arg(ap, char);
    float x = va_arg(ap, float);
    va_end(ap);
    return c + x;
}

int main() {
    return 0;
}
