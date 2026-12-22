// expect-error: use of freed pointer `p` (use-after-free)
// The safety checks see a built-in form of a library function as the function itself
#include <stdlib.h>

int main(void) {
    char *p = __builtin_malloc(4);
    if (!p) return 1;
    p[0] = 1;
    __builtin_free(p);
    return p[0];
}
