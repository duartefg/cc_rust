// expect-error: dereference of `buf`, which may be null
// expect-note: `calloc()` returns null when the allocation fails
void *calloc(int n, int size);
int main() {
    int *buf = calloc(8, 4);
    int sum = 0;
    for (int i = 0; i < 8; i++) {
        sum += buf[i];
    }
    return sum;
}
