// expect-error: cannot borrow `x` as mutable because it is also borrowed as shared
void *malloc(int size);
void free(void *p);

int main() {
    int x = 1;
    const int *r = &x;
    int *m = &x;
    *m = 2;
    return *r;
}
