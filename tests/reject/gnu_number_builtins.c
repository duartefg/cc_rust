// expect-error: `__builtin_nan` takes 1 argument
// expect-error: a `NaN`'s payload must be a string with a number
// expect-error: a `NaN`'s payload must be a string with a number
// expect-error: `long double` values are not supported yet
// expect-error: `long double` values are not supported yet
// expect-error: `__builtin_signbit` needs a real number, not `int*`
// expect-error: `__builtin_isless` needs a floating-point argument
// expect-error: `__builtin_popcount` needs an integer, not `double`
// expect-error: `__builtin_clzll` takes 1 argument
// expect-error: `__builtin_prefetch` needs a pointer
// expect-error: `__builtin_prefetch` needs constant hints
// expect-error: `__builtin_prefetch` takes 1 to 3 arguments
// Wrong uses of gcc's built-ins for numbers and bits
int main(int argc, char **argv) {
    const char *payload = "1";
    double a = __builtin_nan();
    double b = __builtin_nan(payload);
    double c = __builtin_nan("x1");
    double d = (double)__builtin_huge_vall();
    int e = __builtin_signbitl(1.0) + __builtin_signbit(&argc);
    int f = __builtin_isless(1, 2) + __builtin_popcount(1.5) + __builtin_clzll(1, 2);
    __builtin_prefetch(argc);
    __builtin_prefetch(argv, argc);
    __builtin_prefetch(argv, 0, 0, 0);
    return (int)(a + b + c + d) + e + f;
}
