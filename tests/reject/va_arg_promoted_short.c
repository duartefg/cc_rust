// expect-error: `unsigned short` is promoted to `int` when passed through `...`; use `va_arg(ap, int)`
#include <stdarg.h>

int first(int n, ...) {
    va_list ap;
    va_start(ap, n);
    int r = va_arg(ap, unsigned short);
    va_end(ap);
    return r;
}

int main() {
    return first(1, 2);
}
