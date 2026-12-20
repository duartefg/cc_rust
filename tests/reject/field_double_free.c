// expect-error: double free of pointer `s.buf` (value already freed)
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };

int main() {
    struct Buf s;
    s.buf = malloc(4);
    free(s.buf);
    free(s.buf);
    return 0;
}
