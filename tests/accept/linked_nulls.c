// expect-exit: 0
// A pointer that is null exactly when a count is 0, or when a flag is false, may be used where
// the count is above 0, or the flag is set: the checker keeps which pointers are set whenever
// an integer is above 0, also through temporaries, copies and casts.
#include <stdbool.h>
#include <stdlib.h>

typedef struct { int kind; } Item;

static Item items[3] = { {1}, {2}, {3} };

static Item *find(int k) {
    return k >= 0 && k < 3 ? &items[k] : NULL;
}

static int *numbers(size_t n) {
    static int buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    return n <= 8 ? buf : NULL;
}

// `p` is null only when `n` is 0, and read only for `i < n`
static int sum(size_t n) {
    int *p = n > 0 ? numbers(n) : NULL;
    if (n > 0 && !p) return -1;
    int s = 0;
    for (size_t i = 0; i < n; i++) s += p[i];
    return s;
}

// `ok` is only true when `it` is set
static int kind_if_small(int k) {
    Item *it = find(k);
    bool ok = it && (it->kind == 1 || it->kind == 2);
    return ok ? it->kind : 0;
}

int main(void) {
    if (sum(0) != 0 || sum(4) != 10) return 1;
    if (kind_if_small(0) != 1 || kind_if_small(2) != 0 || kind_if_small(7) != 0) return 2;
    return 0;
}
