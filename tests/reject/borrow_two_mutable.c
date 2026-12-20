// expect-error: cannot borrow `x` as mutable more than once at a time
// expect-note: `x` is borrowed here
void *malloc(int size);
void free(void *p);

void inc_both(int *a, int *b) {
    *a += 1;
    *b += 1;
}

int main() {
    int x = 0;
    inc_both(&x, &x);
    return x;
}
