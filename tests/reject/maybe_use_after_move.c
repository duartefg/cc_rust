// expect-error: use of pointer `p` which may have been moved on another branch
// expect-note: value moved here
void *malloc(int size);
void free(void *p);
void take(int *q) {
    free(q);
}

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 1;
    int c = 1;
    if (c) {
        take(p);
    }
    return *p;
}
