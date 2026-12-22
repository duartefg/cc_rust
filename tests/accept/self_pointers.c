// expect-exit: 42
// A pointer into a block stored in that same block, as genann lays out its network: the block
// keeps its owner, which can still use it and free it.
#include <stdlib.h>

struct Net { int total; double *weight; double *output; };

static struct Net *make(int total) {
    struct Net *ret = malloc(sizeof(struct Net) + sizeof(double) * (size_t)total * 2);
    if (!ret) exit(1);
    ret->total = total;
    ret->weight = (double *)((char *)ret + sizeof(struct Net));
    ret->output = ret->weight + ret->total;
    for (int i = 0; i < total; i++) ret->weight[i] = i;
    return ret;
}

struct Ring { struct Ring *next; char text[8]; char *cursor; };

int main(void) {
    struct Net *net = make(4);
    net->output[0] = net->weight[3] * 10;
    int r = (int)net->output[0];
    free(net);

    struct Ring *ring = malloc(sizeof(struct Ring));
    if (!ring) return 1;
    ring->next = ring;
    ring->cursor = ring->text + 2;
    ring->text[2] = 12;
    r += *ring->next->cursor;
    free(ring);
    return r;
}
