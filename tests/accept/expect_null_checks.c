// expect-exit: 0
// A null check inside `__builtin_expect` counts, as one in a plain `if` does: headers write
// `if (likely(p && q))` with `#define likely(x) __builtin_expect(!!(x), 1)`
#include <stdlib.h>
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

struct Iter { int idx; int max; };

static int init(struct Iter *it, int n) {
    if (likely(n > 0 && it)) {
        it->idx = 0;
        it->max = n;
        return 1;
    }
    if (it) it->max = 0;
    return 0;
}

static int first(const int *p) {
    if (unlikely(!p)) return -1;
    return *p;
}

static int either(const int *a, const int *b) {
    if (__builtin_expect(a != NULL, 1)) return *a;
    if (__builtin_expect((long)(b == NULL), 0)) return 0;
    return *b;
}

int main(void) {
    struct Iter it;
    int v = 7;
    int *heap = malloc(sizeof(int));
    if (unlikely(heap == NULL)) return 1;
    *heap = 3;
    int r = init(&it, 4) + it.max + first(&v) + either(NULL, heap) + first(NULL);
    free(heap);
    return r == 1 + 4 + 7 + 3 - 1 ? 0 : 1;
}
