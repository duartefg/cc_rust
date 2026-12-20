// expect-error: use of pointer `p` which may already be freed on another branch
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    *p = 1;
    int c = 1;
    if (c) {
        free(p);
    }
    return *p;
}
