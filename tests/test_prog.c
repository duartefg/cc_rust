int printf(const char *fmt, int a, int b);

int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

int main(void) {
    int n = 10;
    int res = fib(n);
    printf("fib(%d) = %d\n", n, res);
    return 0;
}
