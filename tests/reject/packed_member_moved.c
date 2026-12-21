// expect-error: double free of pointer `n.owned` (value already freed)
// Ownership is tracked through the unaligned members of a packed struct
#include <stdlib.h>

struct Node { char pad; char *owned; } __attribute__((packed));

int main(void) {
    struct Node n;
    n.owned = malloc(4);
    free(n.owned);
    free(n.owned);
    return 0;
}
