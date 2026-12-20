// expect-exit: 3
// A field that owns memory on only some paths is freed through a drop flag.
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };

int fill(int c) {
    struct Buf s;
    s.len = 0;
    if (c) {
        s.buf = malloc(4);
        if (!s.buf) return 1;
        *s.buf = c;
        s.len = *s.buf;
    }
    return s.len;
}

int main() {
    int i = 0;
    int total = 0;
    while (i < 3) {
        total += fill(i % 2 + 1) - i % 2;
        i++;
    }
    return total;
}
