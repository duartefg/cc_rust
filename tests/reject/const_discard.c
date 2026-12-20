// expect-error: cannot convert `const int*` to `int*`: this discards `const`
void *malloc(int size);
void free(void *p);

int main() {
    int x = 1;
    const int *r = &x;
    int *w = r;
    *w = 2;
    return x;
}
