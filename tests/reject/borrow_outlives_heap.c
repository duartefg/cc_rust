// expect-error: `*p` is freed when `p` goes out of scope, but it is still borrowed
void *malloc(int size);
void free(void *p);

int main() {
    const int *r;
    {
        int *p = malloc(4);
        if (!p) return 1;
        *p = 7;
        r = p;
    }
    return *r;
}
