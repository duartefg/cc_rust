// expect-exit: 13
// Borrows last until their final use (non-lexical lifetimes), not to the end of scope.
void *malloc(int size);
void free(void *p);

int main() {
    int x = 1;
    int y = 2;
    int *m = &x;
    *m = 5;
    x = x + 1;
    m = &y;
    x = x + 1;
    *m = 3;
    int r = *m;
    return x + y + r;
}
