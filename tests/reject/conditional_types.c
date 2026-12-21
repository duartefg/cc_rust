// expect-error: the arms of `?:` have different types: `struct S` and `int`
// expect-error: `?:` condition must be a scalar (integer, float, or pointer)
// expect-error: cannot assign to non-lvalue expression
struct S { int a; };

int main(void) {
    struct S s;
    s.a = 1;
    int n = 1;
    n ? s : 1;
    s ? 1 : 2;
    int m = 0;
    n ? n : m = 4;
    return 0;
}
