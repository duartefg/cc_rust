// expect-exit: 0
// `free` of a pointer is refused only when it was not allocated on every path that leads to
// it: one that came from `malloc` on some path, from the caller, or from memory, may be heap.
#include <stdlib.h>

static int fallback;

static int pick(int c) {
    int *p = c ? malloc(sizeof *p) : &fallback;
    if (!p) return -1;
    *p = c;
    int v = *p;
    if (c) free(p);
    return v;
}

static void release(char **slot) {
    free(*slot);
    *slot = NULL;
}

static void drop(void *p) { free(p); }

int main(void) {
    char *name = malloc(8);
    if (!name) return 1;
    release(&name);
    char *other = malloc(4);
    if (!other) return 1;
    drop(other);
    return pick(1) == 1 && pick(0) == 0 && name == NULL ? 0 : 1;
}
