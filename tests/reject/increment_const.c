// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to `const`-qualified variable
// `x++` writes to `x`, also through a pointer to `const`.
int next(const int *p) { return (*p)++; }

int main(void) {
    const int limit = 3;
    limit++;
    return next(&limit);
}
