// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `b`, which may be null
// expect-error: dereference of `c`, which may be null
// expect-error: dereference of `d`, which may be null
// expect-error: dereference of `e`, which may be null
// An error code whose address is taken tells about a pointer only until a call or a store may
// change it, a pointer whose address is taken tells nothing about others, and a loop that waits
// for a variable that something else may set does come to an end.
#include <stdlib.h>

void clear(int *rc);
int get(int **out);
void start(volatile int *flag);

int call_changes_code(void) {
    int rc;
    int *a = malloc(sizeof(int));
    if (a == 0) rc = 7; else rc = 0;
    clear(&rc);
    int v = 0;
    if (rc == 0) v = *a;
    free(a);
    return v;
}

int store_changes_code(int x) {
    int rc = 0, other = 0;
    int *b = malloc(sizeof(int));
    if (b == 0) rc = 7;
    int *at = x ? &rc : &other;
    *at = 0;
    int v = 0;
    if (rc == 0) v = *b;
    free(b);
    return v;
}

int pointer_filled_later(int x) {
    static int one = 1;
    int *p = 0, *c = 0;
    if (x) {
        p = &one;
        c = &one;
    }
    get(&p);
    if (p) return *c;
    return 0;
}

int null_after(int x) {
    int *d = 0;
    int rc = get(&d);
    if (x) d = 0;
    if (rc == 0) return *d;
    return 0;
}

int waits(void) {
    volatile int done = 0;
    int *e = malloc(sizeof(int));
    start(&done);
    done = 0;
    while (!done) { }
    int v = *e;
    free(e);
    return v;
}

int main(void) { return 0; }
