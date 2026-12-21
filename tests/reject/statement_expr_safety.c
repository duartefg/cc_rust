// expect-error: use of moved pointer `owner`
// expect-error: use of dangling pointer `inner`: `local` is no longer in scope
// expect-error: dereference of `maybe`, which may be null
// expect-error: use of dangling pointer `({ ... })`: `local` is no longer in scope
// expect-error: use of possibly-uninitialized variable `unset`
// expect-error: use of possibly-uninitialized variable `({ ... })`
// expect-error: use of possibly-uninitialized variable `m`
// The checks look inside `({ ... })`, and its variables are gone after it
#include <stdlib.h>
int main(void) {
    int *owner = malloc(4);
    if (!owner) return 1;
    int *taken = ({ int *p = owner; p; });
    *owner = 1;
    int *inner = ({ int local = 1; &local; });
    int n = *inner;
    int *maybe = ({ int *p = malloc(4); p; });
    *maybe = 1;
    int m = ({ int unset; unset; });
    return n + m + (taken != NULL);
}
