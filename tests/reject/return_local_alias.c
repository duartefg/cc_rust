// expect-error: cannot return reference to local variable `x` (dangling stack pointer)
void *malloc(int size);
void free(void *p);
int *f() {
    int x = 1;
    int *p = &x;
    return p;
}

int main() {
    return 0;
}
