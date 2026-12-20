// expect-error: `va_start` used in a function with fixed arguments
int f(int n) {
    va_list ap;
    va_start(ap, n);
    return 0;
}

int main() {
    return f(1);
}
