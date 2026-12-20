// expect-error: use of freed pointer `p` (use-after-free)
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 1;
    free(p);
    return *p;
}
