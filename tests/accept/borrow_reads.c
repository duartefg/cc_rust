// expect-exit: 42
// Reading memory while a mutable borrow of it is in use: directly, through a function
// that only reads, and through a `const` pointer that only the call has. As in liburing's
// `sq = &ring->sq; head = load_head(ring); tail = sq->tail;`
struct Queue { unsigned *head; unsigned tail, size; };
struct Ring { struct Queue q; unsigned flags; };

static unsigned load_head(const struct Ring *ring) { return *ring->q.head; }
static unsigned load_flags(struct Ring *ring) { return ring->flags; }   // Only reads
static unsigned used(const struct Queue *q) { return q->tail - *q->head; }

static unsigned push(struct Ring *ring) {
    struct Queue *q = &ring->q;
    unsigned head = load_head(ring), tail = q->tail;
    if (tail - head >= q->size) return 0;
    unsigned flags = load_flags(ring);
    q->tail = tail + 1 + flags;
    return used(&ring->q) + ring->q.tail;
}

int main(void) {
    int x = 1;
    int *m = &x;
    int y = x;           // A read while `m` is in use
    *m = 3;
    unsigned head = 5;
    struct Ring ring = { { &head, 20, 64 }, 0 };
    return y + x + (int)push(&ring) + 1;   // 1 + 3 + (16 + 21) + 1
}
