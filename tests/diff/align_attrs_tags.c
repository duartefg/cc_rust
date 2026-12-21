// `_Alignas`, `_Alignof` (and `alignas`, `alignof`, `__alignof__`), C23 `[[...]]` attributes,
// and struct tags defined in a block, which hide the outer ones until it ends
#include <stdio.h>
#include <stddef.h>
#include <stdalign.h>
struct S { int a; };
typedef struct S GS;
struct Holder { char c; _Alignas(16) int x; alignas(double) char d; _Alignas(0) short s; };
[[deprecated]] static int old(void) { return 1; }
[[nodiscard, gnu::noinline]] static int twice(int x) { return 2 * x; }
[[noreturn]] void quit(void);
static int pick(int k) {
    switch (k) {
    case 0:
        k += 10;
        [[fallthrough]];
    case 1:
        return k;
    }
    return -1;
}
struct [[gnu::packed]] P { char c; int i; };
struct Q { char c; int i [[gnu::aligned(8)]]; };
int main(void) {
    [[maybe_unused]] int unused = 3;
    int x [[maybe_unused]] = 4;
    _Alignas(32) char buf[4];
    alignas(16) int a16 = 7;
    printf("%zu %zu %zu %zu\n", _Alignof(double), alignof(struct Holder), __alignof__(long), __alignof__ x);
    printf("%zu %zu %zu %zu\n", sizeof(struct Holder), offsetof(struct Holder, x), offsetof(struct Holder, d), offsetof(struct Holder, s));
    printf("%zu %zu %zu %zu\n", _Alignof(int[3]), _Alignof(char *), sizeof(struct P), offsetof(struct Q, i));
    printf("%d %d %d %d %d %d\n", ((size_t)buf % 32) == 0, ((size_t)&a16 % 16) == 0, old(), twice(x), pick(0), pick(1));
    struct S outer = { 1 };
    {
        struct S { double d; char c; };
        struct S inner = { 2.5, 'z' };
        GS viaTypedef = { 9 };
        printf("%zu %.1f %c %d %zu\n", sizeof(struct S), inner.d, inner.c, viaTypedef.a, sizeof(GS));
        {
            struct S deeper = { 1.5, 'q' };
            union S2 { int i; char c[8]; } u = { 0 };
            printf("%.1f %zu\n", deeper.d, sizeof u);
        }
    }
    struct S again = { 5 };
    printf("%d %d %zu\n", outer.a, again.a, sizeof(struct S));
    return 0;
}
