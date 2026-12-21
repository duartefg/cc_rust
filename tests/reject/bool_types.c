// expect-error: mismatched types in variable initializer: expected `_Bool`, found `struct Point`
// expect-error: cannot compare `_Bool` with `int*`
// expect-error: mismatched types: expected `int`, found `int*`
// expect-error: `_Bool` is promoted to `int` when passed through `...`; use `va_arg(ap, int)`
// expect-error: mismatched types in variable initializer: expected `char*`, found `_Bool*`
// Only a `_Bool` takes a pointer, as whether it is null; other integers do not.
struct Point { int x; };

int first(int n, ...) {
    va_list ap;
    va_start(ap, n);
    _Bool b = va_arg(ap, _Bool);
    va_end(ap);
    return b;
}

int main(void) {
    struct Point p = { 1 };
    int x = 0, *q = &x;
    _Bool b = p;
    _Bool c = q;
    if (c == q) x = 1;
    x = q;
    char *text = &c;
    return first(1, b);
}
