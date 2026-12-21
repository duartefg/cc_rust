// expect-error: a `__thread` variable in a function must be `static` or `extern`
// expect-error: a function cannot be `__thread`
// expect-error: a typedef cannot be `__thread`
__thread int f(void);
typedef __thread int tint;
int main(void) {
    __thread int local = 0;
    return local;
}
