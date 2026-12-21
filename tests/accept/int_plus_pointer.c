// expect-exit: 42
// `int + pointer` and `2[array]` mean the same as `pointer + int` and `array[2]`
#include <stdlib.h>
struct P { int x, y; };
static int a[4] = { 1, 2, 3, 4 };
static int *q = 1 + a;
static int calls;
static int next(void) { return ++calls; }
int main(void) {
    const char *s = 1 + "xyz";
    unsigned len = 2;
    const void *v = a;
    int *p = 1 + a, t = 0;
    p = 1 + p;
    t += *p + 2[a];                                    // 6
    t += *(1 + q);                                     // 9
    t += s[0] == 'y';                                  // 10
    t += *(const int *)(len * sizeof(int) + (const char *)v);   // 13
    struct P *ps = malloc(3 * sizeof(struct P));
    if (!ps) return 1;
    (1 + ps)->x = 9;
    2[ps].y = 10;
    t += 1[ps].x + (2 + ps)->y;                        // 32
    free(ps);
    t += *(next() + a) + next()[a];                    // 37
    2[a] += 2;
    t += a[2];                                         // 42
    return t;
}
