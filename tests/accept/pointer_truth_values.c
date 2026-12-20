// expect-exit: 27
// Pointers are truth values: `!p`, `p && q` and `p || q` work like on integers.
int main() {
    int x = 1;
    int *p = &x;
    int *n = 0;
    int r = 0;
    r = r * 2 + !p;          // 0
    r = r * 2 + !n;          // 1
    r = r * 2 + (p && n);    // 2
    r = r * 2 + (p || n);    // 5
    r = r * 2 + (n || p);    // 11
    r = r * 2 + (p && p);    // 23
    if (!n && p) r += 4;     // 27
    return r;
}
