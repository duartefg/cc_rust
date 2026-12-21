// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `a`, which may be null
// The checks after `if (!a && n) return;` that do not show that `n` is above 0, or that
// come after `n` or `a` is changed
#include <stddef.h>

int get(void);

// `n` may be below 0 with `a` null
static int signed_not_zero(const int *a, int n) {
    if (!a && n > 0) return -1;
    if (n) return a[0];
    return 0;
}

// `n` is changed after the test
static int changed(const int *a, unsigned n) {
    if (!a && n) return -1;
    n = n + 1;
    if (n > 0) return a[0];
    return 0;
}

static int reloaded(const int *a, unsigned n) {
    if (!a && n) return -1;
    n = (unsigned)get();
    return n ? a[0] : 0;
}

// Another bit of `n` may be set
static int other_bits(const int *a, unsigned n) {
    if (!a && (n & 4)) return -1;
    if (n) return a[0];
    return 0;
}

// Below 0 is not above 0
static int negative(const int *a, int n) {
    if (!a && n >= 0) return -1;
    if (n != 0) return a[0];
    return 0;
}

// `i` may start below 0
static int start(const int *a, int n, int i) {
    if (!a && n) return -1;
    for (; i < n; i++) return a[i];
    return 0;
}

// A `short` counted up may wrap around to below 0
static int short_count(const int *a, int n) {
    if (!a && n) return -1;
    for (short i = 0; i < n; i++) return a[0];
    return 0;
}

// The test is on another variable
static int other(const int *a, size_t n, size_t m) {
    if (!a && n) return -1;
    return m > 0 ? a[0] : 0;
}

// The pointer is set after the test
static int moved(const int *a, size_t n) {
    if (!a && n) return -1;
    if (get()) a = NULL;
    return n ? a[0] : 0;
}

int main(void) {
    return signed_not_zero(NULL, -1) + changed(NULL, 0) + reloaded(NULL, 0) + other_bits(NULL, 1) +
           negative(NULL, -1) + start(NULL, 0, -1) + other(NULL, 0, 1) + moved(NULL, 0) + short_count(NULL, 0);
}
