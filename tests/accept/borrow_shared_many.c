// expect-exit: 12
// Any number of shared borrows may coexist with reads of the original.
void *malloc(int size);
void free(void *p);

int main() {
    int x = 4;
    const int *a = &x;
    const int *b = &x;
    int y = x;
    return *a + *b + y;
}
