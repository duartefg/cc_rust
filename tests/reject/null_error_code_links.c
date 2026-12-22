// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `b`, which may be null
// expect-error: dereference of `c`, which may be null
// expect-error: dereference of `d`, which may be null
// An error code of 0 tells that a pointer is not null only if the code is surely not 0 on
// every path where the pointer is null: not when it is set to 0 there, nor to what a call
// returns, nor when the pointer is set to null after the code was, nor when a test only says
// that the code is not above 0.
#include <stdlib.h>

int step(void);

int zero_on_null(void) {
    int rc;
    int *a = malloc(sizeof(int));
    if (a == 0) rc = 0; else rc = 1;
    if (rc == 0) return *a;
    free(a);
    return 0;
}

int call_on_null(void) {
    int rc;
    int *b = malloc(sizeof(int));
    if (b == 0) rc = step(); else rc = 0;
    if (rc == 0) return *b;
    free(b);
    return 0;
}

int null_after(int x) {
    int rc = 7;
    int *c = malloc(sizeof(int));
    if (c) rc = 0;
    if (x) { free(c); c = 0; }
    if (rc == 0) return *c;
    free(c);
    return 0;
}

int not_above(void) {
    int rc;
    int *d = malloc(sizeof(int));
    if (d == 0) rc = -1; else rc = 0;
    if (rc <= 0) {
        int v = *d;
        free(d);
        return v;
    }
    free(d);
    return 0;
}

int main(void) { return 0; }
