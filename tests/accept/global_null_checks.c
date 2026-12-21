// expect-exit: 42
// A null check of a global pointer lasts until something may have changed the pointer.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Node { int v; struct Node *next; };
struct Log { int level; void (*lock)(int); int *count; };
struct Log L;
int *g, *h;
static char *name;
static struct Node *head;
static int locks, total;
static void lock(int on) { locks += on; }

static int direct(void) { return g ? *g : 0; }
static int early(void) { if (!g) return 0; int a = *g; return a + *g; }
static int both(void) { if (g != NULL && h != NULL) return *g + *h; return 0; }
static int either(void) { if (!g || *g == 0) return 0; return *g; }
static int member(void) { if (L.count) return *L.count; return 0; }
static void call(void) { if (L.lock) L.lock(1); }
static int stored(void) {
    int n = 3;
    int *p = &n;
    if (!g) return 0;
    *p = 4;                   // An `int` is not a pointer
    total = 1;                // Another global
    L.level = 2;              // Another member
    return *g + n;
}
static int assigned(void) {
    g = malloc(sizeof(int));
    if (!g) return 0;
    *g = 5;
    int r = *g;
    free(g);
    g = NULL;
    return r;
}
static int library(void) { if (!name) return 0; printf("%s", name); return (int)strlen(name) + name[0]; }
static int asserted(void) { if (!head) { fputs("no head\n", stderr); exit(1); } return head->v; }
static int loop(void) {
    int s = 0;
    if (!g) return 0;
    for (int i = 0; i < 3; i++) s += *g;
    return s;
}

int main(void) {
    static int two = 2, three = 3;
    static struct Node n = { 1, NULL };
    int t = direct() + early() + both() + member() + library();   // 0
    call();
    t += assigned();                           // 5
    g = &two; h = &three; head = &n;
    name = "";
    L.lock = lock; L.count = &two;
    call();
    t += direct() + early() + both();          // 2 + 4 + 5 = 11
    t += either() + member() + stored();       // 2 + 2 + 6 = 10
    t += library() + asserted() + loop();      // 0 + 1 + 6 = 7
    return t + locks + 8;                      // 33 + 1 + 8
}
