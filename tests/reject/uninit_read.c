// expect-error: use of possibly-uninitialized variable `x`
void *malloc(int size);
void free(void *p);
int main() {
    int x;
    int y = x + 1;
    return y;
}
