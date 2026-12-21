// expect-exit: 0
// Function pointers borrow nothing and own nothing: checks, copies and calls leave them usable
#include <stdlib.h>

struct Config { int level; };
typedef int (*handler)(int);

static int echo(int x) { return x; }
static handler choose(struct Config *c) { return c->level > 0 ? echo : NULL; }
handler installed;

int main(void) {
    struct Config c;
    c.level = 1;
    handler h = choose(&c);
    c.level = 2;            // `h` does not keep `c` borrowed
    handler copy = h;
    installed = h;
    handler now = installed;
    if (!h || !copy || !now) return 1;
    int *p = malloc(sizeof(int));
    if (!p) return 1;
    *p = h(3) + copy(4) + now(5);
    int r = *p;             // `p` is freed on return
    return r == 12 ? 0 : 1;
}
