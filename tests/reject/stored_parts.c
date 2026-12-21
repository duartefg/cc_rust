// expect-error: use of moved pointer `whole`
// expect-error: use of moved pointer `lent`
// expect-error: use of moved pointer `given`
// expect-error: use of pointer `maybe` which may have been moved on another branch
// expect-error: use of dangling pointer `part`: `box.text` is no longer in scope
// expect-error: use of freed pointer `rest` (use-after-free)
// Storing a pointer computed from an owned one moves the owner. So its address cannot be
// taken until it is set again. A computed pointer does not outlive the new owner either.
#include <stdlib.h>
#include <string.h>

struct Box { char *text; };
static char *kept;
static const char *label;
static void set_label(const char *s) { label = s; }
static void look(char **p) { if (*p) label = "seen"; }

int main(int argc, char **argv) {
    char *whole = malloc(4);
    kept = whole + 1;
    if (whole) return 1;

    char *lent = malloc(4);
    set_label(lent);
    if (lent) return 1;

    char *given = malloc(4);
    { struct Box box = { given }; }
    look(&given);

    char *maybe = malloc(4);
    if (argc > 1) kept = maybe;
    look(&maybe);

    char *first = malloc(4);
    if (!first) return 1;
    char *part = strcpy(first, "a");
    { struct Box box = { first }; }
    if (*part) return 1;

    char *second = malloc(4);
    if (!second) return 1;
    char *rest = second + 1;
    char *owner = second;
    free(owner);
    return *rest;
}
