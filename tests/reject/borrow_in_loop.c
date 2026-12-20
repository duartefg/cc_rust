// expect-error: cannot use `x` because it is mutably borrowed
void *malloc(int size);
void free(void *p);

int main() {
    int x = 0;
    int *m = &x;
    int i = 0;
    while (i < 3) {
        x = x + 1;
        *m = *m + 1;
        i++;
    }
    return x;
}
