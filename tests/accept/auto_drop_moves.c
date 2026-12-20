// expect-exit: 5
void *malloc(int size);
void free(void *p);
int main() {
    int *a = malloc(4);
    *a = 5;
    int *b = a;
    int c = 1;
    int *d = 0;
    if (c) {
        d = malloc(4);
        *d = 1;
    }
    return *b;
}
