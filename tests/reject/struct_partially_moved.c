// expect-error: use of moved pointer `s.buf`
// expect-note: value moved here
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };

int length(struct Buf b) {
    return b.len;
}

int main() {
    struct Buf s;
    s.buf = malloc(4);
    if (!s.buf) return 1;
    s.len = 1;
    int *q = s.buf;
    *q = 0;
    return length(s);
}
