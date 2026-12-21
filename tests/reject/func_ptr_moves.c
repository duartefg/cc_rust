// expect-error: use of moved pointer `p`
// expect-error: use of freed pointer `q` (use-after-free)
// expect-error: use of possibly-uninitialized variable `f`
// Arguments move through a function pointer as through a name, and `(*free)` is `free`
#include <stdlib.h>

int main(void) {
    void (*release)(void *) = free;
    int *p = malloc(4), *q = malloc(4);
    int (*f)(void);
    if (!p || !q) return 1;
    *p = 1;
    release(p);
    (*free)(q);
    return *p + *q + f();
}
