// expect-error: use of variable `x` which is uninitialized on some control-flow paths
void *malloc(int size);
void free(void *p);
int main() {
    int x;
    int c = 1;
    if (c) {
        x = 5;
    }
    return x;
}
