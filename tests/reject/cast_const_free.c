// expect-error: cannot free `view`: it borrows from `p`, which owns the memory
// expect-error: cannot free `m`: it borrows from `p`, which owns the memory
// expect-error: use of dangling pointer `m`: `inner` is no longer in scope
// expect-error: cannot free `p` because `*p` is borrowed
// A cast may drop `const`, but the pointer still borrows from the owner.
#include <stdlib.h>
#include <string.h>

int direct(void) {
    char *p = malloc(4);
    if (!p) return 1;
    p[0] = 0;
    const char *view = p;
    free((void *)view);
    return 0;
}
int through_a_copy(void) {
    char *p = malloc(4);
    if (!p) return 1;
    p[0] = 0;
    const char *view = p;
    char *m = (char *)view;
    free(m);
    return 0;
}
int outlives(int c) {
    char *m = 0;
    {
        char inner = 'x';
        const char *view = &inner;
        m = (char *)view;
        if (c) m[0] = 'y';
    }
    return m[0];
}
int after_free(void) {
    char *p = malloc(4);
    if (!p) return 1;
    p[0] = 0;
    char *m = (char *)(const char *)p;
    free(p);
    return m[0];
}
int main(void) { return 0; }
