// expect-error: `_Atomic` is only supported on integers, pointers, `float` and `double`
// expect-error: `__atomic_load_n` takes 2 arguments
// expect-error: `__atomic_load_n` needs a pointer to the value
// expect-error: `__atomic_store_n` changes what it points to, which is `const`
// expect-error: `__atomic_fetch_add` needs a pointer to an integer or a pointer
// expect-error: `__atomic_fetch_and` needs a pointer to an integer
// expect-error: `__atomic_load` works on values of 1, 2, 4 or 8 bytes, not 3
// expect-error: `__atomic_store_n` needs a value of type `int` here
// expect-error: `__atomic_load_n` needs an integer here
// expect-error: this operator is not supported on an `_Atomic` value of this type
// expect-error: an `_Atomic` `float` or `double` cannot be assigned to
// Wrong uses of the atomic built-ins and `_Atomic`
#include <stdlib.h>

struct Three { char a, b, c; };
struct Big { long a, b; };
_Atomic struct Big whole;

void f(const int *ro, int *p, double *d, struct Three *t, int **pp) {
    __atomic_load_n(p);
    __atomic_load_n(5, __ATOMIC_SEQ_CST);
    __atomic_store_n(ro, 1, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(d, 1, __ATOMIC_SEQ_CST);
    __atomic_fetch_and(pp, 1, __ATOMIC_SEQ_CST);
    struct Three r;
    __atomic_load(t, &r, __ATOMIC_SEQ_CST);
    __atomic_store_n(p, "text", __ATOMIC_SEQ_CST);
    __atomic_load_n(p, 1.5);
    _Atomic int n = 1;
    n *= 2;
    _Atomic double x = 1.0;
    x = 2.0;
}
