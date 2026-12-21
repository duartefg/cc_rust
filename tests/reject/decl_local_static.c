// expect-error: the initializer of static `calls` is not a constant
// expect-error: mismatched types in static initializer: expected `int*`, found `int`
// expect-error: a `for` loop cannot declare a `static` variable
// expect-error: redefinition of `twice` in the same scope
// expect-error: cannot find value `inner` in this scope
// A `static` local is set before the program starts, and only its block can name it.
int counter(int first) {
    static int calls = first;
    static int *where = 5;
    for (static int i = 0; i < 3; i++) calls += i;
    static int twice;
    int twice = 2;
    { static int inner = 1; calls += inner; }
    return calls + twice + inner;
}

int main(void) {
    return counter(1);
}
