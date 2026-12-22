// expect-error: use of pointer `p` which may have been moved on another branch
// expect-error: use of moved pointer `q`
// expect-error: use of freed pointer `r` (use-after-free)
// Only where `realloc` failed is the old pointer still usable: not where it succeeded, nor
// before its result is tested, nor once the old pointer has been set again.
#include <stdlib.h>

int main(int argc, char **argv) {
    char *p = malloc(4);
    if (!p) return 1;
    char *grown = realloc(p, (size_t)argc * 8);
    if (grown) grown[0] = 1;
    p[0] = 2;

    char *q = malloc(4);
    if (!q) return 1;
    char *more = realloc(q, 8);
    q[0] = 3;
    if (!more) return 1;

    char *r = malloc(4);
    if (!r) return 1;
    char *bigger = realloc(r, 8);
    r = malloc(4);
    if (!r) return 1;
    free(r);
    if (!bigger) return r[0];
    free(bigger);
    (void)argv;
    return 0;
}
