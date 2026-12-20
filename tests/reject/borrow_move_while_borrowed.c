// expect-error: cannot move out of `p` because `*p` is borrowed
void *malloc(int size);
void free(void *p);

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 1;
    const int *r = p;
    int *q = p;
    free(q);
    return *r;
}
