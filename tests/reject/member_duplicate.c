// expect-error: duplicate member `a`
// expect-error: duplicate member `b`
// expect-error: duplicate member `c`
struct S { int a; union { int a; long x; }; };
struct T { struct { int b; }; int b; };
struct U { struct { struct { int c; }; }; union { float c; }; };

int main(void) {
    return 0;
}
