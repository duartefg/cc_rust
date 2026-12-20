// expect-error: dangling pointer: cannot store address of stack variable `x` into outliving pointer `out`
void *malloc(int size);
void free(void *p);
void f(int **out) {
    int x = 1;
    *out = &x;
}

int main() {
    return 0;
}
