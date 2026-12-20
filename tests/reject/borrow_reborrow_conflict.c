// expect-error: cannot assign to `*p` because it is borrowed
void *malloc(int size);
void free(void *p);

int main() {
    int *p = malloc(4);
    if (!p) return 1;
    int *m = &*p;
    *p = 2;
    *m = 3;
    free(p);
    return 0;
}
