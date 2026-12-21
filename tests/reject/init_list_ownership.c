// expect-error: use of moved pointer `p`
// expect-error: use of moved pointer `q`
// expect-error: cannot borrow `x` as mutable more than once at a time
// expect-error: use of dangling pointer `out.buf`: `local` is no longer in scope
// Values in a list are moved and borrowed as in an assignment
#include <stdlib.h>
struct S { char *buf; int n; };
struct Pair { int *a, *b; };

int main(void) {
    char *p = malloc(4);
    struct S s = { p, 4 };
    if (p) return 1;

    int *q = malloc(sizeof(int));
    int *table[1] = { q };
    if (q) return 2;

    int x = 1;
    struct Pair pair = { &x, &x };
    *pair.a = 2;

    struct S out;
    {
        char local = 1;
        struct S in = { &local, 1 };
        out = in;
    }
    out.buf[0] = 1;
    return s.n + (table[0] == 0);
}
