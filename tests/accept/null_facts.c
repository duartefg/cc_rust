// expect-exit: 42
// Null checks that the compiler can follow further than one `if`
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdnoreturn.h>
struct Node { int v; struct Node *next; };
struct Ops { int id; int (*twice)(int); int *(*make)(void); struct { int (*inc)(int); } more; };

static noreturn void fail(const char *msg) { fprintf(stderr, "%s\n", msg); exit(1); }
static void die(void) { fail("die"); }                    // Never returns either
static void spin(int c) { while (1) { if (c) exit(3); c++; } }
__attribute__((__noreturn__)) void stop(void (*f)(void) __attribute__((noreturn)));
void stop(void (*f)(void)) { f(); exit(1); }

static int by_assert(int *p, int c) { if (c) p = NULL; assert(p != NULL); return *p; }
static int *checked(int n, int how) {
    int *p = malloc(sizeof(int));
    if (!p && how == 0) fail("memory");
    if (!p && how == 1) die();
    if (!p) spin(n);
    *p = n;
    return p;
}
static int again(const struct Node *n) {
    if (n == NULL) return 0;
    int t = 0;
    while ((n != NULL) && t < 3) t++;                     // The second check changes nothing
    if (!n || n->v > 100) t = 50;
    return n->v + t;
}
static struct Node pool[8];
static struct Node *new_node(int i) { return i < 8 ? &pool[i] : NULL; }
static struct Node *list(int count) {
    struct Node *head = NULL, *tail = NULL;
    for (int i = 0; i < count; i++) {
        struct Node *node = new_node(i);
        if (node == NULL) exit(1);
        node->v = i;
        node->next = NULL;
        if (head == NULL) { tail = head = node; }
        else { tail->next = node; tail = node; }
    }
    if (head != NULL) tail->next = NULL;
    return head;
}
static int twice(int n) { return 2 * n; }
static int inc(int n) { return n + 1; }
static int seven = 7;
static int *make(void) { return &seven; }
static struct Ops ops = { 1, twice, make, { inc } };
void set_ops(const struct Ops *o) { if (o && o->twice) ops.twice = o->twice; ops.id = 0; }
static int use(const struct Ops *o) { return o->id; }

int main(void) {
    int x = 4, t = by_assert(&x, 0);                      // 4
    int *p = checked(5, 0);
    t += *p;                                              // 9
    free(p);
    struct Node n = { 6, NULL };
    t += again(&n);                                       // 18
    struct Node *l = list(4);
    while (l) { struct Node *next = l->next; t += l->v; l = next; }   // 24
    t += ops.twice(3) + *ops.make() + ops.more.inc(3) + use(&ops);             // 42
    return t;
}
