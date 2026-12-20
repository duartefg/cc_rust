// expect-exit: 2
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    if (!p) return 1;
    free(p);
    p = malloc(4);
    if (!p) return 1;
    *p = 2;
    int v = *p;
    free(p);
    return v;
}
