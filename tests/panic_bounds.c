// Runtime array bounds check: indexing `T[N]` out of range panics.
int printf(const char *fmt, int a);

int main(void) {
    int arr[4];
    for (int i = 0; i < 4; i++) {
        arr[i] = i * i;
    }
    int total = 0;
    for (int i = 0; i <= 4; i++) {   // off-by-one: reads arr[4]
        total += arr[i];
    }
    printf("total=%d\n", total);
    return 0;
}
