// expect-error: `__builtin_unreachable` takes 0 arguments
// expect-error: `__builtin_expect` takes 2 arguments
// expect-error: `__builtin_expect` needs an integer
int main(void) {
    int x = 1;
    if (x > 1) __builtin_unreachable(x);
    long e = __builtin_expect(x);
    long f = __builtin_expect(1.5, 1);
    return (int)e + (int)f;
}
