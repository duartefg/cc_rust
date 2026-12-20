// expect-error: first operand of `va_arg` must be a `va_list`
int f(int n, ...) {
    int x = 0;
    return va_arg(x, int);
}

int main() {
    return 0;
}
