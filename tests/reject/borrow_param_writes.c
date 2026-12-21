// The rule in accept/borrow_param_writes.c is only for memory that came from the caller,
// and only for calls that free nothing
// expect-error: cannot borrow `r` as mutable more than once at a time
// expect-error: cannot borrow `*r` as mutable more than once at a time
// expect-error: use of `e` after `r->q.slots`, which it was copied from, was freed
#include <stdlib.h>
struct Queue { int *slots; unsigned tail, size; };
struct Ring { struct Queue q; int flags; };

static void reset(struct Ring *r) { r->q.tail = 0; }
static void grow(struct Ring *r) { r->q.slots = realloc(r->q.slots, 2 * sizeof(int)); }

// A local of this function
int local(void) {
    struct Ring r = {0};
    struct Queue *q = &r.q;
    reset(&r);
    return (int)q->tail;
}

// Memory this function owns
int owned(void) {
    struct Ring *r = malloc(sizeof *r);
    if (!r) return 0;
    r->q.tail = 0;
    struct Queue *q = &r->q;
    reset(r);
    int t = (int)q->tail;
    free(r);
    return t;
}

// `grow` may free what `e` points to
int stale(struct Ring *r) {
    int *e = r->q.slots;
    grow(r);
    return *e;
}
