// expect-error: cannot assign to `x` because it is borrowed
// expect-note: `x` is borrowed here
// expect-note: borrow later used here
void *malloc(int size);
void free(void *p);

int main() {
    int x = 1;
    const int *r = &x;
    x = 2;
    return *r;
}
