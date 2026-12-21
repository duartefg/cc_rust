// A `const` view of memory that a mutable borrow may still change, kept past the statement,
// is still an error; a read, or a call that only reads, is not (see accept/borrow_reads.c)
// expect-error: cannot borrow `x` as shared because it is also borrowed as mutable
// expect-error: cannot borrow `v` as shared because it is also borrowed as mutable
struct Vec { int *data; int n; };
static const int *first(const struct Vec *v) { return v->data; }

int f(void) {
    int x = 1;
    int *m = &x;
    const int *c = &x;
    *m = 2;
    return *c;
}

int g(struct Vec v) {
    struct Vec *m = &v;
    const int *e = first(&v);
    m->n = 0;
    return *e;
}
