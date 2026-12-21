// expect-error: `A` is already defined as an enumerator
// expect-error: `B` is already defined as an enumerator
// expect-error: `A` is already defined in this scope
// expect-error: redefinition of `C` in the same scope
enum { A, B };
enum { FIRST, A };
int A;
int B(void);

int main(void) {
    enum { C };
    int C = 3;
    return 0;
}
