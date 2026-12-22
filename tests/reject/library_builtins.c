// expect-error: `__builtin_memcpy` is `memcpy`, which is not declared here
// A built-in form of a library function the program has not declared
int main(void) {
    char a[4], b[4] = "abc";
    __builtin_memcpy(a, b, 4);
    return a[0];
}
