// expect-exit: 0
// What an error code tells about a pointer is also known in a function that tests many other
// integers first, as SQLite's `allocateBtreePage` does.
#include <stdlib.h>

static int cell = 5;

static int get(int k, int **out) {
    *out = k ? &cell : 0;
    return k ? 0 : 7;
}

static int many(int x, int k) {
    int f0 = x >> 0 & 1, f1 = x >> 1 & 1, f2 = x >> 2 & 1, f3 = x >> 3 & 1,
        f4 = x >> 4 & 1, f5 = x >> 5 & 1, f6 = x >> 6 & 1, f7 = x >> 7 & 1,
        f8 = x >> 8 & 1, f9 = x >> 9 & 1, f10 = x >> 10 & 1, f11 = x >> 11 & 1,
        f12 = x >> 12 & 1, f13 = x >> 13 & 1, f14 = x >> 14 & 1, f15 = x >> 15 & 1;
    int s = 0;
    if (f0) s++; if (f1) s++; if (f2) s++; if (f3) s++; if (f4) s++; if (f5) s++;
    if (f6) s++; if (f7) s++; if (f8) s++; if (f9) s++; if (f10) s++; if (f11) s++;
    if (f12) s++; if (f13) s++; if (f14) s++; if (f15) s++;
    int *p = 0;
    int rc;
    if (k > 9) rc = 11; else rc = get(k, &p);
    if (rc) return -rc;
    return *p + s;
}

int main(void) {
    return many(0, 1) == 5 && many(1, 1) == 6 && many(0, 0) == -7 && many(0, 10) == -11 ? 0 : 1;
}
