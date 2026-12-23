// expect-exit: 0
// A function that never returns 0 sets an error code as a constant does: `rc = corrupt(5);`.
// Also one that returns its parameter, where it is called with something other than 0, as
// SQLite's `sqlite3ReportError(SQLITE_CORRUPT, line, "database corruption")` does.
#include <stdlib.h>

static int reports;

static int report(int code, int line) {
    reports += line > 0;
    return code;
}

static int corrupt(int line) { return report(11, line); }

// Through a variable, a wider type and a choice of two
static long failed(int is_io) {
    int code = 10;
    if (!is_io) code = corrupt(3);
    return code;
}

static int fill(int *p, int n) {
    p[0] = n;
    return 0;
}

static int by_call(int n) {
    int rc;
    int *p = malloc(sizeof(int));
    if (p == 0) rc = corrupt(1); else rc = fill(p, n);
    int v = -1;
    if (rc == 0) v = p[0];
    free(p);
    return v;
}

static int by_choice(int n) {
    long rc = 0;
    int *p = n > 9 ? 0 : malloc(sizeof(int));
    if (p == 0) rc = n > 99 ? failed(n > 999) : 7;
    if (rc) return (int)-rc;
    *p = n;
    int v = *p;
    free(p);
    return v;
}

int main(void) {
    if (by_call(4) != 4) return 1;
    if (by_choice(5) != 5 || by_choice(10) != -7 || by_choice(100) != -11 || by_choice(1000) != -10) return 2;
    return reports == 1 ? 0 : 3;
}
