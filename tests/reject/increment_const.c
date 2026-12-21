// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot increment/decrement non-lvalue expression
// expect-error: cannot increment/decrement non-lvalue expression
// expect-error: cannot assign to non-lvalue expression
// `++` and `--` write to their operand; `++x` and `a, b` are values, not places.
int read(const int *p) { return ++*p; }

int main(void) {
    const int limit = 3;
    int x = 0, y = 0;
    limit++;
    --limit;
    ++x++;
    ++5;
    (x, y) = 1;
    return read(&x);
}
