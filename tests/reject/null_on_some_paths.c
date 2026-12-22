// expect-error: dereference of `p`, which may be null
// expect-note: `p` is null on some paths that reach the dereference
int main(int argc, char **argv) {
    (void)argv;
    int x = 5;
    int *p = 0;
    if (argc > 1) p = &x;
    return *p;
}
