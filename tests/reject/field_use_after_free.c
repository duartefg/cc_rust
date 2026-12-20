// expect-error: use of freed pointer `o.in.buf` (use-after-free)
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };
struct Outer { int id; struct Buf in; };

int main() {
    struct Outer o;
    o.in.buf = malloc(4);
    if (!o.in.buf) return 1;
    free(o.in.buf);
    return *o.in.buf;
}
