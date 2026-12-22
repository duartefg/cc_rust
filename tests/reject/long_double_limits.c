// expect-error: `long double _Complex` values are not supported yet
// expect-error: cannot apply `%` to `long double` and `int`
// expect-error: `switch` condition must have an integer or `char` type
// `long double _Complex` can be declared but not computed yet: the ABI returns it in two
// x87 registers. Like `double`, a `long double` has no `%` and cannot be a `switch` value.
long double _Complex make(void);

int main(void) {
    long double x = 7.5L;
    long double _Complex z;
    int r = x % 2;
    switch (x) { case 1: return 1; }
    (void)z;
    return r + (int)sizeof(make());
}
