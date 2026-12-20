// expect-error: dereference of `v.data`, which may be null
// expect-note: `malloc()` returns null when the allocation fails
void *malloc(int size);
struct Vec { int *data; int len; };
int main() {
    struct Vec v;
    v.data = malloc(16);
    v.len = 4;
    v.data[0] = 7;
    return v.len;
}
