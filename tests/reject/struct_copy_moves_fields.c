// expect-error: use of moved pointer `a.buf`
// expect-note: value moved here
void *malloc(int size);
void free(void *p);
struct Buf { int *buf; int len; };

int main() {
    struct Buf a;
    struct Buf b;
    a.buf = malloc(4);
    if (!a.buf) return 1;
    b = a;
    return *a.buf;
}
