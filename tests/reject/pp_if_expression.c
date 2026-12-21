// expect-error: expected a value in `#if` expression
// expect-error: division by zero in `#if` expression
#if 1 +
#endif
#if 1 / 0
#endif
// Not evaluated, so not an error
#if 0 && 1 / 0
#endif

int main(void) {
    return 0;
}
