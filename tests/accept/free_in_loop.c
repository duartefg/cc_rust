// expect-exit: 3
void *malloc(int size);
void free(void *p);
int main() {
    int i = 0;
    while (i < 3) {
        int *p = malloc(4);
        if (!p) return 1;
        *p = i;
        free(p);
        i++;
    }
    return i;
}
