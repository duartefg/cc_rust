// expect-exit: 13
// `&*p` reborrows an owned pointer; `p` is usable again once the reborrow is dead.
// Array elements are not tracked, so `swap(&a[0], &a[1])` is allowed.
void *malloc(int size);
void free(void *p);

void swap(int *a, int *b) {
    int t = *a;
    *a = *b;
    *b = t;
}

int *first(int *a, int *b) {
    return a;
}

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    int *m = &*p;
    *m = 5;
    int v = *p;
    free(p);
    int arr[2];
    arr[0] = 1;
    arr[1] = 2;
    swap(&arr[0], &arr[1]);
    int x = 3;
    int y = 4;
    int *f = first(&x, &y);
    *f = 6;
    return v + arr[0] + x;
}
