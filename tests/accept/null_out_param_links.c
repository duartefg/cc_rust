// expect-exit: 0
// An error code tells that a pointer is not null also where the address of either is taken:
// the pointer is set by `get(&p)`, and the code may be by `copy(p, &rc)`, as in SQLite's
// `balance_deeper` and `allocateBtreePage`.
#include <stdlib.h>

#define OK 0
#define CORRUPT 11

static int cells[3] = { 4, 5, 6 };

static int get(int k, int **out) {
    if (k < 0 || k > 2) {
        *out = 0;
        return CORRUPT;
    }
    *out = &cells[k];
    return OK;
}

static void check(const int *p, int *rc) {
    if (*rc == OK && *p == 6) *rc = CORRUPT;
}

// `balance_deeper`: the code is passed on by address, too
static int deeper(int start, int k) {
    int rc;
    int *child = 0;
    rc = start;
    if (rc == OK) {
        rc = get(k, &child);
        check(child, &rc);
        if (k == 0) check(cells, &rc);   // Another path to the test of `rc`
    }
    if (rc) return -rc;
    return *child;
}

// `allocateBtreePage`: one branch only sets the code
static int trunk(int k) {
    int rc;
    int *page = 0;
    if (k > 100) {
        rc = CORRUPT;
    } else {
        rc = get(k, &page);
    }
    if (rc) {
        page = 0;
        return -1;
    }
    return *page;
}

// A null check that sets the code, whose address is taken elsewhere
static int checked(int n) {
    int rc = OK;
    check(cells, &rc);
    int *p = malloc((size_t)n * sizeof(int));
    if (p == 0) rc = CORRUPT;
    int v = -1;
    if (rc == OK) {
        p[0] = n;
        v = p[0];
    }
    free(p);
    return v;
}

int main(void) {
    if (deeper(OK, 1) != 5 || deeper(OK, 2) != -CORRUPT || deeper(3, 1) != -3) return 1;
    if (trunk(0) != 4 || trunk(101) != -1 || trunk(-1) != -1) return 2;
    if (checked(8) != 8) return 3;
    return 0;
}
