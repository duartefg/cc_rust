// expect-exit: 0
// Once its address is taken, a pointer may be freed by the callee, so it is not auto-freed.
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };

void release(struct Buf *b) {
    free(b->buf);
}

void release_ptr(int **pp) {
    free(*pp);
}

int main() {
    struct Buf s;
    s.buf = malloc(4);
    release(&s);
    int *p = malloc(8);
    release_ptr(&p);
    return 0;
}
