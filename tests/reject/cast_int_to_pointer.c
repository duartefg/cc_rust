// expect-error: cannot cast `double` to `int*`
// expect-error: cannot cast `struct S` to `int*`
// Integers can be cast to pointers. Other values cannot.
struct S { int x; };
int main() {
    struct S s = { 1 };
    int *a = (int *)1.5;
    int *b = (int *)s;
    return a == b;
}
