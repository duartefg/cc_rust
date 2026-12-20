// expect-error: cannot free `p` because `*p` is borrowed
// expect-note: `*p` is borrowed here
// expect-note: borrow later used here
void *malloc(int size);
void free(void *p);

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 1;
    const int *r = p;
    free(p);
    return *r;
}
