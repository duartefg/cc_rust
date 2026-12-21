// expect-error: cannot assign to `x` because it is borrowed
// A pointer returned through a function pointer may borrow from the arguments
int *same(int *p) { return p; }

int main(void) {
    int x = 1;
    int *(*f)(int *) = same;
    int *p = f(&x);
    x = 2;
    return *p;
}
