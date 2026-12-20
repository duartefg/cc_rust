// expect-error: second argument of `va_start` must be the last named parameter `b`
int f(int a, int b, ...) {
    va_list ap;
    va_start(ap, a);
    va_end(ap);
    return 0;
}

int main() {
    return f(1, 2);
}
