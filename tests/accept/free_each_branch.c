// expect-exit: 0
void *malloc(int size);
void free(void *p);
int main() {
    int *p = malloc(4);
    int c = 1;
    if (c) {
        free(p);
    } else {
        free(p);
    }
    return 0;
}
