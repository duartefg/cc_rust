// expect-error: dereference of `q`, which may be null
// An atomic built-in dereferences its pointer, so `malloc`'s result needs a check first.
// Passing the pointer only borrows it: `free(q)` after the call is fine.
#include <stdlib.h>

int g(void) {
    int *q = malloc(sizeof *q);
    int v = __atomic_add_fetch(q, 1, __ATOMIC_SEQ_CST);
    free(q);
    return v;
}

int h(void) {
    long *q = malloc(sizeof *q);
    if (!q) return 0;
    __atomic_store_n(q, 1, __ATOMIC_RELAXED);
    long old;
    __atomic_exchange(q, &(long){2}, &old, __ATOMIC_SEQ_CST);
    free(q);
    return (int)old;
}
