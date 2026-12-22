// `__float128` and `_Float128` can be declared: typedefs, struct members, pointers, function
// declarations; sizes, layout and _Generic as in gcc
#include <stdio.h>
typedef __float128 quad;
struct Q { int n; _Float128 x; };
struct Q table[2];
quad *slot;
extern quad qadd(quad a, quad b);
quad (*fp)(quad, quad);
_Static_assert(sizeof(quad) == 16 && _Alignof(quad) == 16, "size");
_Static_assert(sizeof(struct Q) == 32, "layout");
int main(void) {
    printf("%zu %zu %zu\n", sizeof(__float128), sizeof table, _Generic((quad *)0, __float128 *: 1, default: 2) + 0ul);
    slot = &table[1].x;
    printf("%d\n", (int)((char *)slot - (char *)table));
    return 0;
}
