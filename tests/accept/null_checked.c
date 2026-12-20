// expect-exit: 41
// Every way of checking an allocation for null is understood by the checker.
void *malloc(int size);
void *calloc(int n, int size);
void free(void *p);
void exit(int code);
struct Vec { int *data; int len; };

int sum(const int *xs, int n) {     // parameters are trusted, like references in Rust
    int s = 0;
    for (int i = 0; i < n; i++) s += xs[i];
    return s;
}

int main() {
    int total = 0;

    int *a = malloc(4);             // early return
    if (!a) return 1;
    *a = 1;

    int *b = malloc(4);             // guarded block
    if (b != 0) {
        *b = 2;
        total += *b;
        free(b);
    }

    int *c = malloc(4);             // `exit()` never returns
    if (c == 0) exit(1);
    *c = 3;

    int *d = calloc(4, 4);          // `&&` checks before the right side runs
    while (d && d[0] < 4) {
        d[0] = d[0] + 1;
    }
    if (!d || d[0] != 4) return 2;  // `||` returns before a null `d` is used

    struct Vec v;                   // struct fields
    v.data = malloc(8);
    if (!v.data) return 3;
    v.data[0] = 10;
    v.data[1] = 20;
    v.len = 2;

    int x = 1;                      // null on some paths, then checked
    int *e = 0;
    if (total > 0) e = &x;
    if (e) total += *e;

    total += *a + *c + d[0] + sum(v.data, v.len);   // 3 + 1 + 3 + 4 + 30
    free(a);
    free(c);
    free(d);
    free(v.data);
    return total;
}
