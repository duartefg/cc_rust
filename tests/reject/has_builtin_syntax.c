// expect-error: `__has_builtin` takes a parenthesized name
#if __has_builtin("__builtin_trap")
#endif
int main(void) { return 0; }
