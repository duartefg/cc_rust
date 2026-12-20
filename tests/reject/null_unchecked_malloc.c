// expect-error: dereference of `p`, which may be null
// expect-note: `malloc()` returns null when the allocation fails
void *malloc(int size);
int main() {
    int *p = malloc(4);
    *p = 1;
    return 0;
}
