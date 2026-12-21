// expect-error: an array needs a size here
// expect-error: an array needs a size here
// expect-error: an array needs a size here
// expect-error: cannot take the size of `int[]`
struct Middle { int n; int a[]; int b; };
struct Alone { int a[]; };
union InUnion { int n; int a[]; };
struct Fine { int n; int a[]; };

int main(void) {
    struct Fine f;
    f.n = 1;
    return sizeof(f.a);
}
