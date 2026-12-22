// expect-exit: 0
// A count set to exactly 0 where its pointer is null tells, by not being 0, that the pointer
// is not: `while (n--)` as in SQLite's page cache, also for a signed count that a caller could
// make negative. And a `case` body that comes before the test leading to it, as in SQLite's
// `resolveExprStep`, keeps what that test said.
#include <stdlib.h>

struct List { int count; int items[4]; };
struct Expr { int op; struct List *args; };

static int sum_slots(char *buf, int n, int size) {
    if (buf == NULL) n = 0;
    int total = 0;
    while (n--) {
        total += *buf;
        buf = &buf[size];
    }
    return total;
}

static int second_arg(struct Expr *e) {
    switch (e->op) {
        case 1:
            return -1;
        case 2: {
            struct List *args = e->args;
            int n = args ? args->count : 0;
            if (n == 2) return args->items[1];
            return 0;
        }
    }
    return 0;
}

int main(void) {
    char buf[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    struct List list = { 2, { 10, 20, 0, 0 } };
    struct Expr call = { 2, &list }, bare = { 2, NULL };
    int ok = sum_slots(buf, 4, 2) == 1 + 3 + 5 + 7 && sum_slots(NULL, 3, 2) == 0;
    ok = ok && second_arg(&call) == 20 && second_arg(&bare) == 0;
    return ok ? 0 : 1;
}
