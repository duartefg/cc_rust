// expect-error: use of moved pointer `kept`
// expect-error: use of moved pointer `freed`
// expect-error: use of moved pointer `nested`
// expect-error: use of moved pointer `exposed`
// expect-error: use of moved pointer `returned`
// expect-error: use of moved pointer `unknown`
// expect-error: use of freed pointer `part` (use-after-free)
// expect-error: use of dangling pointer `end`: `scoped` is no longer in scope
// expect-error: use of dangling pointer `rest`: `gone` is no longer in scope
// expect-error: cannot free `inner`: it was computed from `whole`, which owns the memory
// expect-error: cannot borrow `*lent` as mutable because it is also borrowed as shared
// A function that may free or store a pointer takes it, also through another function. What
// is computed from an owned pointer does not outlive it.
#include <stdlib.h>
#include <string.h>

struct Node { char *name; };
static struct Node node;
void somewhere(char *s);

static void store(char *s) { node.name = s + 1; }
static void maybe_free(char *s, int c) { if (c) { char *t = s; free(t); } }
static void pass_on(char *s) { store(s); }
static void through_address(char *s) { char **p = &s; free(*p); }
static char *same(char *s) { return s; }
static void use(char *s) { s[0] = 1; }

char *find(int n) {
    char *gone = malloc(4);
    if (!gone) return NULL;
    use(gone);
    char *rest = gone + n;
    return rest;
}

int main(int argc, char **argv) {
    char *kept = malloc(4), *freed = malloc(4), *nested = malloc(4), *exposed = malloc(4);
    store(kept);
    if (kept) return 1;
    maybe_free(freed, argc);
    if (freed) return 1;
    pass_on(nested);
    if (nested) return 1;
    through_address(exposed);
    if (exposed) return 1;

    char *returned = malloc(4), *unknown = malloc(4);
    node.name = same(returned);
    if (returned) return 1;
    somewhere(unknown);
    if (unknown) return 1;

    char *base = malloc(4);
    char *part = same(base);
    free(base);
    if (*part) return 1;

    char *end;
    {
        char *scoped = malloc(4);
        if (!scoped) return 1;
        end = strcpy(scoped, "a");
    }
    if (*end) return 1;

    char *whole = malloc(4);
    char *inner = whole + 1;
    free(inner);

    char *lent = malloc(4);
    const char *reader = lent;
    use(lent);
    return reader == NULL;
}
