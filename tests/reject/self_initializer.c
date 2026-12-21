// expect-error: use of possibly-uninitialized variable `x`
int main(void) {
    int x = 1;
    {
        int x = x + 1;   // The inner `x`, as in C
        return x;
    }
}
