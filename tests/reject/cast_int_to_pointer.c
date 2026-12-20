// expect-error: cannot cast `int` to `int*`
// Only the null pointer constant `0` can become a pointer.
int main() {
    int *p = (int *)4096;
    return *p;
}
