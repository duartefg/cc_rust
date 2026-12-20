// expect-error: cannot pass a value of type `struct S` through `...`
struct S {
    int a;
};

int printf(const char *fmt, ...);

int main() {
    struct S s;
    s.a = 1;
    printf("%d", s);
    return 0;
}
