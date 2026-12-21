// `__builtin_unreachable()` and `__builtin_trap()` end a path, as `abort()` does, so the null
// checks after `if (!p) __builtin_unreachable();` know `p` is not null. `__has_builtin`
// tells which built-ins exist, and `__builtin_expect(e, c)` is `e`. Also `__builtin_ia32_pause()`,
// and a stray `;` at file scope.
#include <stdio.h>
#include <stdlib.h>
#if defined(__has_builtin) && __has_builtin(__builtin_unreachable) && !__has_builtin(__builtin_popcount_none)
#  define UNREACHABLE() __builtin_unreachable()
#else
#  define UNREACHABLE() do {} while (0)
#endif
#define ASSUME(c) if (!(c)) { UNREACHABLE(); }
#define likely(x) __builtin_expect(!!(x), 1)
static int first(const int *p) {
    ASSUME(p != NULL);
    return p[0];
}
static int sign(int x) {
    if (x > 0) return 1;
    if (x < 0) return -1;
    if (x == 0) return 0;
    __builtin_unreachable();
}
static int spin(int n) {
    int done = 0;
    while (done < n) {
        __builtin_ia32_pause();   // The `pause` hint of spin loops
        done++;
    }
    return done;
};                                // A stray `;` after a function, which gcc accepts
;
int main(int argc, char **argv) {
    (void)argv;
    int v[2] = { 7, 8 };
    int *heap = malloc(sizeof(int));
    if (!heap) __builtin_trap();
    *heap = 5;
    long e = __builtin_expect(argc, 1);
    printf("%d %d %d %ld %d\n", first(v), sign(-3), *heap, e, likely(argc > 0) ? 1 : 2);
    free(heap);
#if __has_builtin(__builtin_ia32_pause)
    printf("%d pause\n", spin(3));
#endif
    if (argc > 5) __builtin_trap();
    return 0;
}
