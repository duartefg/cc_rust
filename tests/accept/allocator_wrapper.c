// expect-exit: 9
// A function of the file that returns new memory is an allocator: its caller owns the result,
// as it owns what `malloc` returns. `xmalloc` stops the program when `malloc` fails, so its
// result is never null and needs no check; `node_new` builds on it. What the caller does not
// free is freed automatically.
#include <stdio.h>
#include <stdlib.h>

static _Noreturn void out_of_memory(void) {
    fputs("out of memory\n", stderr);
    exit(1);
}

static void *xmalloc(size_t size) {
    void *p = malloc(size ? size : 1);
    if (!p) out_of_memory();
    return p;
}

typedef struct Node {
    int value;
    int *extra;   // Owned by the node
} Node;

static Node *node_new(int value) {
    Node *n = xmalloc(sizeof *n);
    n->value = value;
    n->extra = xmalloc(sizeof(int));
    *n->extra = value * 2;
    return n;
}

int main(void) {
    Node *n = node_new(3);
    int total = n->value + *n->extra;
    free(n->extra);
    int *scratch = xmalloc(4 * sizeof(int));
    scratch[0] = total;
    return scratch[0];   // `n` and `scratch` are freed here
}
