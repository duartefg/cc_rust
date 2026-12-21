// expect-error: use of variable `n` which is uninitialized on some control-flow paths
// expect-error: use of possibly-uninitialized variable `m`
// expect-error: dereference of null pointer `p`
// An arm of a `?:` condition that leaves the variable unset still counts.
int a(int c, int d) { int n; if (c ? (n = 1, 1) : d) return n; return 0; }
int b(int c) { int m; if (c ? (m = 1, 1) : 0) return 0; return m; }
int e(int *p, int c) { if (p ? 0 : 1) return *p; return c; }
int main(void) { return 0; }
