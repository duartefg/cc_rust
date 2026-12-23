// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `b`, which may be null
// expect-error: dereference of `c`, which may be null
// expect-error: dereference of `d`, which may be null
// expect-error: dereference of `e`, which may be null
// expect-error: dereference of `f`, which may be null
// expect-error: dereference of `g`, which may be null
// These functions may return 0: on one path, for the argument they get, once the parameter is
// set or its address passed on, in a narrower type, or as another file may define them.
#include <stdlib.h>

void change(int *code);

static int sometimes(int x) {
    if (x > 5) return 0;
    return 11;
}

static int same(int code) { return code; }

static int reset(int code, int x) {
    if (x) code = 0;
    return code;
}

static int passed_on(int code) {
    change(&code);
    return code;
}

static unsigned char narrow(int code) { return (unsigned char)code; }

__attribute__((weak)) int replaced(void) { return 11; }

static int around(int n) { return n > 0 ? around(n - 1) : 0; }

#define USE(p, call) \
    int rc = 0; \
    int *p = malloc(sizeof(int)); \
    if (p == 0) rc = call; \
    int v = 0; \
    if (rc == 0) v = *p; \
    free(p); \
    return v;

int on_a_path(int x) { USE(a, sometimes(x)) }
int by_argument(int x) { USE(b, same(x)) }
int when_set(int x) { USE(c, reset(11, x)) }
int by_address(void) { USE(d, passed_on(11)) }
int cut_off(void) { USE(e, narrow(256)) }
int elsewhere(void) { USE(f, replaced()) }
int in_circles(int x) { USE(g, around(x)) }

int main(void) { return 0; }
