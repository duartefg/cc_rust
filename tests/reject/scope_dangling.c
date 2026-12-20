// expect-error: use of dangling pointer `p`: `x` is no longer in scope
void *malloc(int size);
void free(void *p);
int main() {
    int *p = 0;
    {
        int x = 3;
        p = &x;
    }
    return *p;
}
