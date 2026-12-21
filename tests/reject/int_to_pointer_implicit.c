// expect-error: mismatched types in variable initializer: expected `int*`, found `int`
// Only a cast turns an integer into a pointer.
int main(void) { int n = 1; int *p = n; return p != 0; }
