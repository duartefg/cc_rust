// expect-error: cannot cast `const int*` to `int*`: this discards `const`
// A shared borrow cannot be cast into a mutable one.
int main() {
    int x = 1;
    const int *view = &x;
    int *m = (int *)view;
    *m = 2;
    return x;
}
