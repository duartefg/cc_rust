// expect-error: cannot apply binary operator to `int` and `int*`
// Only `+` works in either order
int f(int *p) { return *(1 - p); }
int main(void) { return 0; }
