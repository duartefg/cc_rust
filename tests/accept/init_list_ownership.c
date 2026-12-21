// expect-exit: 42
// Lists own what they are given: freed once, on every path, also when set again in a loop
#include <stdlib.h>
struct Buf { int *data; int n; struct { char *name; } tag; };
struct Node { int v; struct Node *next; };

static struct Buf make(int n) {
    struct Buf b = { malloc(sizeof(int)), n, { 0 } };
    return b;
}
static void set(struct Buf *b, int *to) { b->data = to; }

int main(void) {
    int total = 0;
    for (int i = 0; i < 3; i++) {
        struct Buf b = { .n = i, .data = malloc(sizeof(int)) };
        if (!b.data) return 1;
        *b.data = i;
        if (i == 1) {
            free(b.data);
            continue;
        }
        total += *b.data;                 // 0 + 2
    }
    struct Buf made = make(5);
    if (made.data) total += made.n;       // 7
    free(made.data);                      // A pointer from a call is not freed automatically
    struct Buf later = { 0 };
    later.data = malloc(sizeof(int));
    if (later.data) *later.data = 1;
    int five = 5;
    struct Buf filled = { 0 };
    set(&filled, &five);
    total += *filled.data;                // 12
    struct Node last = { 10, 0 }, middle = { 10, &last }, first = { 10, &middle };
    for (const struct Node *n = &first; n; n = n->next) total += n->v;
    return total;
}
