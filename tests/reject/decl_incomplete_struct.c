// expect-error: `struct Handle` is an incomplete type
// expect-error: `struct Handle` is an incomplete type
// Pointers to a struct that is never defined are fine; anything that needs its
// size or members is not.
struct Handle *open_handle(void);

int main(void) {
    struct Handle *h = open_handle();
    struct Handle copy;
    return h->fd;
}
