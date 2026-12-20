// expect-error: `x` does not live long enough
void *malloc(int size);
void free(void *p);

int main() {
    int *r;
    {
        int x = 7;
        int *p = &x;
        r = &*p;
    }
    return *r;
}
