// expect-error: dereference of `p`, which may be null
// expect-error: dereference of `it`, which may be null
// expect-error: dereference of `t`, which may be null
// What links a pointer to a count or a flag holds only as far as it goes: `i <= n` lets `i`
// reach `n`, which may be 0; a flag that is also set without the pointer says nothing about it;
// and -1 cast to `unsigned` is not 0.
#include <stdbool.h>
#include <stddef.h>

typedef struct { int kind; } Item;

Item *find(int k);
int *numbers(size_t n);

int one_too_many(size_t n) {
    int *p = n > 0 ? numbers(n) : NULL;
    int s = 0;
    for (size_t i = 0; i <= n; i++) s += p[i];
    return s;
}

int flag_set_otherwise(int k, bool extra) {
    Item *it = find(k);
    bool ok = it || extra;
    return ok ? it->kind : 0;
}

int negative_count(int k) {
    Item *t = find(k);
    int n = t ? 0 : -1;
    unsigned u = (unsigned)n;
    return u ? t->kind : 0;
}
