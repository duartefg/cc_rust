// expect-error: dereference of `p`, which may be null
// expect-error: dereference of `q`, which may be null
// expect-error: dereference of null pointer `r`
// A count that is not 0 tells that its pointer is not null only if the count is exactly 0
// where the pointer is null: not when it is only known not to be above 0, nor when it is set
// to a negative number there. A branch that can never run sets nothing.
struct Item { int value; };
struct Item *find(void);

int not_above(int n) {
    struct Item *p = 0;
    if (n > 0) p = find();
    if (!p && n > 0) return 0;
    while (n--) {
        if (p->value) return 1;
    }
    return 0;
}

int negative(struct Item *q, int n) {
    if (q == 0) n = -1;
    while (n--) {
        if (q->value) return 1;
    }
    return 0;
}

int never_set(void) {
    struct Item item = { 1 };
    int c = 0;
    struct Item *r = 0;
    if (c) r = &item;
    return r->value;
}

int main(void) { return 0; }
