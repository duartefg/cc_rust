// expect-exit: 7
// Struct copies move field ownership; returning a struct hands its fields to the caller.
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };

struct Buf make(int v) {
    struct Buf s;
    s.buf = malloc(4);
    if (s.buf) *s.buf = v;
    s.len = 1;
    return s;
}

int main() {
    struct Buf a;
    struct Buf b;
    a = make(7);
    b = a;
    int v = *b.buf;
    free(b.buf);
    return v;
}
