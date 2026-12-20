// expect-error: dereference of `xs`, which may be null
// expect-note: `malloc()` returns null when the allocation fails
// Casting the result of malloc() does not make it non-null.
void *malloc(int size);
int main() {
    int *xs = (int *)malloc(4 * sizeof(int));
    xs[0] = 1;
    return 0;
}
