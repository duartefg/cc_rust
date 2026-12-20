// expect-error: cannot assign to `s.inner.a` because it is borrowed
void *malloc(int size);
void free(void *p);

struct Inner { int a; int b; };
struct S { int n; struct Inner inner; };

int main() {
    struct S s;
    s.inner.a = 1;
    int *pa = &s.inner.a;
    s.inner.a = 5;
    return *pa;
}
