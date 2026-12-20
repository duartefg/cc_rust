// expect-exit: 7
void *malloc(int size);
void free(void *p);
struct S {
    int a;
};

int main() {
    int x = 3;
    const int *p = &x;
    struct S s;
    s.a = 4;
    struct S *sp = &s;
    if (x > 5) {
        return *p;
    }
    return *p + sp->a;
}
