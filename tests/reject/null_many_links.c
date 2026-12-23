// expect-error: dereference of `p`, which may be null
// Links are forgotten also for the last of many variables: `rc` may be set to 0 by `clear`.
#include <stdlib.h>

int get(int k, int **out);
void clear(int *rc);

int many(int x, int k) {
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
    clear(&rc);
    if (rc) return -rc;
    return *p + s;
}

int main(void) { return 0; }
