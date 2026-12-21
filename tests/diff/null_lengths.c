// A pointer that may be null only when a length is 0, as in xxhash and yyjson: after
// `if (!p && len) return;`, `p` is not null where `len` is above 0, in `while (len > 0)`,
// `for (i = 0; i < len; i++)`, `while (len--)` or one `case` per length of `switch (len & 3)`.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// xxhash: the length is masked, then counted down
static unsigned long finalize(const unsigned char *p, size_t len) {
    if (p == NULL && len != 0) abort();
    unsigned long h = 0;
    len &= 31;
    while (len >= 4) { h += p[0]; p += 4; len -= 4; }
    while (len > 0) { h += *p++; --len; }
    return h;
}

// xxhash: one case per length
static unsigned long tail(const unsigned char *p, size_t len) {
    if (p == NULL && len != 0) abort();
    unsigned long h = 0;
    switch (len & 3) {
        case 3: h += *p++; /* fallthrough */
        case 2: h += *p++; /* fallthrough */
        case 1: h += *p++; break;
        default: break;
    }
    return h;
}

static int sum(const int *a, int n) {
    if (!a && n) return -1;
    int s = 0;
    for (int i = 0; i < n; i++) s += a[i];
    return s;
}

static int sum_down(const int *a, int n) {
    if (!a && n > 0) return -1;
    int s = 0;
    while (n > 0) s += a[--n];
    return s;
}

// yyjson: an empty string may be null
static int starts_with(const char *s, size_t len, char c) {
    if (len == 0) return 0;
    if (!s) return -1;
    return s[0] == c;
}

static size_t copy(char *dst, const char *src, size_t len) {
    if (!src && len) return 0;
    if (len) memcpy(dst, src, len);
    if (len > 1) return (size_t)src[1];
    return len;
}

static int first(const int *a, unsigned n) {
    if (n != 0 && a == NULL) return -2;
    return n ? a[0] : -1;
}

static size_t count_down(char *dst, const char *src, size_t n) {
    if (!src && n) return 0;
    size_t k = 0;
    while (n--) { dst[k] = *src++; k++; }
    return k;
}
static int idx(const int *a, size_t n) {
    if (!a && n) return -1;
    int s = 0;
    for (size_t i = 0; i < n; i++) s += a[i];
    return s;
}
static int copied(const int *a, size_t n) {
    if (!a && n) return -1;
    size_t m = n;
    n = 0;
    return m ? a[0] : (int)n;
}
static int guarded(const int *a, int n) {
    if (n > 0 && !a) return -1;
    int s = 0;
    for (int i = 0; i < n; ++i) s += a[i];
    return s;
}
int main(void) {
    unsigned char b[7] = {1, 2, 3, 4, 5, 6, 7};
    int a[3] = {10, 20, 30};
    char d[4], d2[4];
    printf("%lu %lu %lu %lu\n", finalize(b, 7), finalize(NULL, 0), tail(b, 7), tail(NULL, 0));
    printf("%d %d %d %d\n", sum(a, 3), sum(NULL, 0), sum_down(a, 3), sum_down(NULL, 0));
    printf("%d %d %zu %zu\n", starts_with("x", 1, 'x'), starts_with(NULL, 0, 'x'), copy(d, "abc", 3), copy(d, NULL, 0));
    printf("%d %d\n", first(a, 3), first(NULL, 0));
    int a2[2] = {3, 4};
    printf("%zu %zu %d %d %d %d %d\n", count_down(d2, "abc", 3), count_down(d2, NULL, 0), idx(a2, 2), idx(NULL, 0),
           copied(a2, 1), guarded(a2, 2), guarded(NULL, -3));
    return 0;
}
