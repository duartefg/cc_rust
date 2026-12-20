// expect-error: cannot use `x` because it is mutably borrowed
void *malloc(int size);
void free(void *p);

int main() {
    int x = 1;
    int *m = &x;
    int y = x;
    *m = 3;
    return y;
}
