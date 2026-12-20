// expect-error: dereference of null pointer `p`
void *malloc(int size);
int main() {
    int *p = malloc(4);
    if (p == 0) {
        *p = 1;   // the branch where `p` is null
        return 1;
    }
    *p = 2;
    return 0;
}
