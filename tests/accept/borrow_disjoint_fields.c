// expect-exit: 8
// Borrowing one field leaves the other fields free to use.
void *malloc(int size);
void free(void *p);

struct S { int a; int b; };

int main() {
    struct S s;
    s.a = 1;
    s.b = 2;
    int *pa = &s.a;
    s.b = 5;
    *pa = 3;
    return s.a + s.b;
}
