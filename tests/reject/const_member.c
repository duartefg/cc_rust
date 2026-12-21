// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to `const`-qualified variable
// expect-error: cannot assign to a struct with a `const` member
struct In { int v; };
struct S { int x; int list[2]; struct In in; const struct { int fixed; }; };

void change(const struct S *p, struct S *q) {
    p->x = 1;
    p->list[0] = 1;
    p->in.v = 1;
    q->fixed = 1;
    q->x = 1;
    *q = *p;
}

int main(void) {
    return 0;
}
