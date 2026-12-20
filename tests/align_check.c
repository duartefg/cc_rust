// Compiled by gcc and linked with tests/align_test.c: each function returns
// its frame address mod 16, which is 0 only if the caller's `call` was 16-byte aligned.
#define CHK(n, ...) int chk##n(__VA_ARGS__) { return (int)(((unsigned long)__builtin_frame_address(0)) % 16); }
CHK(0, void)
CHK(1, int a)
CHK(2, int a, int b)
CHK(3, int a, int b, int c)
CHK(7, int a, int b, int c, int d, int e, int f, int g)
CHK(8, int a, int b, int c, int d, int e, int f, int g, int h)
CHK(9, int a, int b, int c, int d, int e, int f, int g, int h, int i)
