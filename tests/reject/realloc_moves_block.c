// expect-error: use of freed pointer `second` (use-after-free)
// `realloc` may move the memory to a new block and free the old one, so a pointer computed
// from the old pointer must not be used after it, as after `free`.
#include <stdlib.h>

int main(void) {
    int *items = malloc(4 * sizeof(int));
    if (!items) return 1;
    items[1] = 7;
    int *second = items + 1;
    int *more = realloc(items, 1000 * sizeof(int));
    if (!more) return 1;
    int v = *second;
    free(more);
    return v;
}
