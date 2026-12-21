// expect-exit: 42
// A call that frees nothing may change memory that came from the caller while a pointer
// into it is in use, as in liburing's `sq = &ring->sq; sqe = _io_uring_get_sqe(ring);
// tail = sq->sqe_tail;`. The pointer still points to it, and sees the new values.
struct Queue { int *slots; unsigned tail, size; };
struct Ring { struct Queue q; int flags; };

static int *next(struct Ring *r) {
    struct Queue *q = &r->q;
    return &q->slots[q->tail++ % q->size];
}
static void reset(struct Ring *r) { r->q.tail = 0; }

static unsigned two(struct Ring *r) {
    struct Queue *q = &r->q;
    *next(r) = 7;
    unsigned after = q->tail;   // 1
    reset(r);
    return after + q->tail;     // 1 + 0
}

static unsigned field(struct Ring *r) {
    unsigned *t = &r->q.tail;
    next(r);
    next(r);
    *t += 10;
    return *t;                  // 12
}

int main(void) {
    int cells[4] = {0};
    struct Ring ring = { { cells, 0, 4 }, 0 };
    unsigned a = two(&ring);
    unsigned b = field(&ring);
    return (int)(a + b) + cells[0] + 22;   // 1 + 12 + 7 + 22
}
