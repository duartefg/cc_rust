// expect-exit: 6
void *malloc(int size);
void free(void *p);
void make(int **out) {
    int *h = malloc(4);
    if (!h) return;
    *h = 6;
    *out = h;
}

int main() {
    int *p = 0;
    make(&p);
    int v = *p;
    free(p);
    return v;
}
