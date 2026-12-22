// expect-exit: 0
// A borrow is not in use after a call that never returns: `die(&g, ...)`, which ends with
// `longjmp`, as mujs's regular expression compiler does, or a function declared `noreturn`.
// `longjmp` frees no memory, so a function that may call it can still be lent `&g`.
#include <setjmp.h>
#include <stdlib.h>

struct Node { int v; };
struct Parser { jmp_buf kaboom; const char *error; struct Node pool[4]; int n; };

static void die(struct Parser *g, const char *message) {
    g->error = message;
    longjmp(g->kaboom, 1);
}

static struct Node *node_new(struct Parser *g, int v) {
    if (g->n == 4) die(g, "too many nodes");
    struct Node *node = &g->pool[g->n++];
    node->v = v;
    return node;
}

static int count(struct Parser *g, const struct Node *node) {
    if (node->v < 0) die(g, "bad node");
    return g->n;
}

static int compile(int v) {
    struct Parser g = {0};
    if (setjmp(g.kaboom)) return -1;
    struct Node *node = node_new(&g, v);
    if (g.n > 3) die(&g, "unexpected end");
    int n = count(&g, node);
    return node->v + n;
}

_Noreturn static void fail(struct Parser *g) { (void)g; exit(2); }

static int checked(int v) {
    struct Parser g = {0};
    struct Node *node = node_new(&g, v);
    if (node->v > 100) fail(&g);
    return node->v;
}

int main(void) {
    return compile(4) == 5 && compile(-1) == -1 && checked(7) == 7 ? 0 : 1;
}
