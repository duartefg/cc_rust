// expect-error: only `float`, `double` and `long double` can be `_Complex`
// expect-error: integer imaginary constants are not supported
// Integer complex types, which gcc has, are not supported
_Complex int counts;
double _Complex scale(void) { return 3i; }
