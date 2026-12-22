// expect-error: use of moved pointer `b`
// expect-error: use of moved pointer `d`
// expect-error: use of freed pointer `e` (use-after-free)
// A block may hold pointers into itself and keep its owner, but a pointer stored in another
// block still moves its owner, and freeing a block that points to itself frees it.
#include <stdlib.h>

struct Ring { struct Ring *next; char text[8]; char *cursor; };

int main(void) {
    struct Ring *a = malloc(sizeof(struct Ring)), *b = malloc(sizeof(struct Ring));
    if (!a || !b) return 1;
    a->next = b;
    free(b);

    struct Ring *c = malloc(sizeof(struct Ring)), *d = malloc(sizeof(struct Ring));
    if (!c || !d) return 1;
    c->cursor = d->text + 1;
    d->text[0] = 1;

    struct Ring *e = malloc(sizeof(struct Ring));
    if (!e) return 1;
    e->next = e;
    free(e);
    return e->text[0];
}
