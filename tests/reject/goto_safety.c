// expect-error: use of variable `x` which is uninitialized on some control-flow paths
// expect-error: use of freed pointer `p` (use-after-free)
// expect-error: dereference of `q`, which may be null
// expect-error: use of dangling pointer `p`: `inner` is no longer in scope
// expect-error: use of dangling pointer `p`: `(compound literal)` is no longer in scope
#include <stdlib.h>
int skipped(int c) {
    if (c) goto end;
    int x = 1;
    x++;
end:
    return x;
}
int freed(int c) {
    char *p = malloc(4);
    if (!p) return 1;
    p[0] = 1;
    free(p);
    goto use;
use:
    return p[0];
}
int unchecked(void) {
    char *q = malloc(4);
    if (!q) goto use;
    q[0] = 1;
use:
    return q[0];
}
int dangling(int c) {
    int *p = &c;
    {
        int inner = 4;
        p = &inner;
        if (c) goto out;
        c = 1;
    }
out:
    return *p;
}
int literal(int c) {
    int *p = &c;
    { p = &(int){ 5 }; }
    return *p;
}
int main(void) { return 0; }
