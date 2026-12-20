// expect-error: cannot return reference to local variable `x` (dangling stack pointer)
void *malloc(int size);
void free(void *p);
int *f() {
    int x = 1;
    return &x;
}

int main() {
    return 0;
}
