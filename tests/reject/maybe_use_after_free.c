// expect-error: use of pointer `p` which may already be freed on another branch
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    if (!p) return 1;
    *p = 1;
    int c = 1;
    if (c) {
        free(p);
    }
    return *p;
}
