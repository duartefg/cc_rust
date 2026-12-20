// Runtime integer-overflow panic (rustc debug build semantics).
int printf(const char *fmt, int a);

int add(int a, int b) {
    return a + b;
}

int main(void) {
    printf("ok=%d\n", add(40, 2));
    printf("boom=%d\n", add(2147483647, 1));
    return 0;
}
