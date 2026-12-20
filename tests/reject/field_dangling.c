// expect-error: use of dangling pointer `h.ptr`: `x` is no longer in scope
struct Holder { int *ptr; };

int main() {
    struct Holder h;
    {
        int x = 1;
        h.ptr = &x;
    }
    return *h.ptr;
}
