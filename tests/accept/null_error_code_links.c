// expect-exit: 0
// An error code set to something other than 0 where a pointer is null tells, by being 0, that
// the pointer is not: `if (rc == 0)`, `if (!rc)` and `if (rc) return` after it, as SQLite does
// with its result codes. Also through a `goto` to a shared exit.
#include <stdlib.h>

#define OK 0
#define NOMEM 7
#define CORRUPT 11

struct Page { int no; int data[4]; };

static int read_into(char *buf, int n) {
    for (int i = 0; i < n; i++) buf[i] = (char)(i + 1);
    return OK;
}

// SQLite's `sqlite3VdbeReprepareOnBind`: set in both branches, tested after
static int first_byte(int n) {
    int rc;
    char *rec = malloc((size_t)n + 1);
    if (rec == 0) {
        rc = NOMEM;
    } else {
        rc = read_into(rec, n);
    }
    int out = -1;
    if (rc == OK) out = rec[0];
    free(rec);
    return out;
}

// `sqlite3VtabCallCreate`: the null test and the error code in one branch
static int module_no(struct Page *mod) {
    int rc;
    if (mod == 0 || mod->no < 0) {
        rc = CORRUPT;
    } else {
        rc = read_into((char *)mod->data, 4);
    }
    if (!rc) return mod->no;
    return -1;
}

// `sqlite3BtreeOpen`: a jump to a shared exit, which tests the error code
static int open_page(int no) {
    int rc = OK;
    int *page = malloc(4 * sizeof(int));
    if (page == 0) {
        rc = NOMEM;
        goto out;
    }
    page[0] = no;
    rc = no < 0 ? CORRUPT : OK;
out:
    if (rc != OK) {
        free(page);
        return -1;
    }
    int v = page[0];
    free(page);
    return v;
}

// `vdbeSorterSetupMerge`: a step that may fail, then a null check that sets the code
static int setup(int fail) {
    int rc = fail ? CORRUPT : OK;
    int *reader = 0;
    if (rc == OK) {
        reader = calloc(1, sizeof(int));
        if (reader == 0) rc = NOMEM;
    }
    int v = -1;
    if (rc == OK) {
        *reader = 5;
        v = *reader;
    }
    free(reader);
    return v;
}

int main(void) {
    int ok = first_byte(3) == 1;
    struct Page m = { 4, { 0 } };
    ok = ok && module_no(&m) == 4 && module_no(NULL) == -1;
    ok = ok && open_page(9) == 9 && open_page(-1) == -1;
    ok = ok && setup(0) == 5 && setup(1) == -1;
    return ok ? 0 : 1;
}
