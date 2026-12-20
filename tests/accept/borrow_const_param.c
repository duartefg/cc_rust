// expect-exit: 14
// Passing an owned pointer as `const T *` lends it instead of moving it.
void *malloc(int size);
void free(void *p);

int sum(const int *p, int n) {
    int t = 0;
    int i = 0;
    while (i < n) {
        t = t + p[i];
        i++;
    }
    return t;
}

int main() {
    int *p = malloc(8);
    if (!p) return 1;
    p[0] = 3;
    p[1] = 4;
    int a = sum(p, 2);
    int b = sum(p, 2);
    *p = 0;
    return a + b;
}
