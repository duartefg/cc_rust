void *malloc(int size);
void free(void *ptr);
int printf(const char *fmt, int v);

int *make_box(int val) {
    int *box = malloc(4);
    if (!box) return 0;
    *box = val;
    return box; // Ownership MOVED to caller -> no free() inserted here!
}

int process(int flag) {
    int *a = make_box(10); // Owned, as if from malloc: make_box returns new memory, or null
    if (!a) return 1;
    int *b = malloc(4);
    if (!b) return 1;
    *b = 25;

    if (flag) {
        free(b); // Manually freed on `then` branch -> drop flag cleared!
    }

    int *temp = malloc(4);
    if (!temp) return 1;
    *temp = 7;

    int res = *a + *temp;
    free(a);
    return res; // `temp` is automatically freed here, and `b` is conditionally freed via drop flag!
}

int main(void) {
    int out = process(0);
    printf("Result with auto-drop = %d\n", out);
    return 0;
}
