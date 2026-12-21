// expect-error: use of moved pointer `whole`
// expect-error: use of moved pointer `returned`
// expect-error: use of moved pointer `box.from`
// expect-error: use of pointer `maybe.from` which may have been moved on another branch
// expect-error: use of moved pointer `outer.body.from`
// expect-error: use of dangling pointer `rest`: `gone` is no longer in scope
// Storing a struct moves the owners of the pointers in it. The address of a struct cannot
// be taken while a local variable has, or had, memory that was moved out of it.
#include <stdlib.h>

struct Span { char *from; char *to; };
struct Doc { int id; struct Span body; };
static struct Span kept;
static void keep(struct Span s) { kept = s; }
static struct Span same(struct Span s) { return s; }
static char *start(struct Span s) { return s.from; }
static int look(struct Span *s) { return s->from != NULL; }
static int look_at_doc(struct Doc *d) { return d->id; }

int main(int argc, char **argv) {
    char *whole = malloc(4);
    struct Span s = { whole + 1, NULL };
    keep(s);
    if (whole) return 1;

    char *returned = malloc(4);
    struct Span t = { returned + 1, NULL };
    kept = same(t);
    if (returned) return 1;

    struct Span box = { malloc(4), NULL };
    { struct Span owner = box; }
    int n = look(&box);

    struct Span maybe = { malloc(4), NULL };
    if (argc > 1) { char *owner = maybe.from; free(owner); }
    n += look(&maybe);

    struct Doc outer = { 1, { malloc(4), NULL } };
    struct Span inner = outer.body;
    n += look_at_doc(&outer);

    char *rest;
    {
        char *gone = malloc(4);
        if (!gone) return 1;
        struct Span u = { gone + 1, NULL };
        rest = start(u);
    }
    return n + *rest;
}
