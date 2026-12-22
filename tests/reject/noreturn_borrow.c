// expect-error: cannot borrow `g` as mutable more than once at a time
// expect-error: cannot borrow `g` as mutable more than once at a time
// A helper that may return still ends a borrow in use after it only if it frees nothing:
// one that calls an unknown function, or that longjmps only sometimes, may come back after
// freeing what the borrow points to.
#include <setjmp.h>
#include <stdlib.h>

struct Node { int v; };
struct Parser { jmp_buf kaboom; struct Node *pool; int n; };

void report(struct Parser *g);

static void warn(struct Parser *g) { report(g); }

static void maybe_die(struct Parser *g) {
    if (g->n > 8) longjmp(g->kaboom, 1);
    free(g->pool);
    g->pool = NULL;
}

static struct Node *node_new(struct Parser *g) { return &g->pool[g->n++]; }

int unknown_helper(struct Parser g) {
    struct Node *node = node_new(&g);
    if (g.n > 3) warn(&g);
    return node->v;
}

int sometimes(struct Parser g) {
    struct Node *node = node_new(&g);
    if (g.n > 3) maybe_die(&g);
    return node->v;
}

int main(void) { return 0; }
