// Runtime division by zero panics instead of raising SIGFPE.
int divide(int a, int b) {
    return a / b;
}

int main(void) {
    return divide(10, 0);
}
