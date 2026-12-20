// expect-error: dereference of `p`, which may be null
// expect-note: `p` is null on some paths that reach the dereference
int main() {
    int x = 5;
    int c = 0;
    int *p = 0;
    if (c) p = &x;
    return *p;
}
