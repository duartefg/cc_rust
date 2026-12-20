// expect-error: dereference of `p`, which may be null
void *malloc(int size);
int main() {
    int *p = malloc(4);
    int force = 1;
    if (p || force) {
        *p = 1;   // `force` alone gets here, with `p` still null
    }
    return 0;
}
