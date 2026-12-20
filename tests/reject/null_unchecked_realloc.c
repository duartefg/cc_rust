// expect-error: dereference of `q`, which may be null
// expect-note: `realloc()` returns null when the allocation fails
void *malloc(int size);
void *realloc(void *p, int size);
int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 1;
    int *q = realloc(p, 8);
    q[1] = 2;
    return 0;
}
