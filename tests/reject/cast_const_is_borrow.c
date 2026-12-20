// expect-error: cannot free `p` because `*p` is borrowed
// expect-note: `*p` is borrowed here
// expect-note: borrow later used here
// An explicit cast to `const T *` is a shared borrow, like the implicit conversion.
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 3;
    const int *view = (const int *)p;
    free(p);
    return *view;
}
