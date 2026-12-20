void *malloc(int size);

int main(void) {
    int *p = malloc(4);
    *p = 99;
    int *q = p;   // Ownership moves from `p` to `q`
    return *p;    // Compile-time error: `p` was moved!
}
