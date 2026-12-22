// expect-error: dereference of `two_callers`, which may be null
// expect-error: dereference of `cleared_below`, which may be null
// expect-error: dereference of `by_callback`, which may be null
// expect-error: dereference of `escaped`, which may be null
// expect-error: dereference of `by_address`, which may be null
// expect-error: dereference of `unchecked`, which may be null
// expect-error: dereference of `one_path`, which may be null
// expect-error: dereference of `never_called`, which may be null
// A function starts with what holds at every call of it, and a call ends a check only if the
// function, or one it calls, may set the pointer to null. So these are still errors: a call
// before the pointer is set, a callee's callee that clears it, a library function that calls
// back into the file, a global whose address is passed on, a function called by address,
// a pointer set to what may be null, or set on some paths only, and a function nothing calls.
#include <stdlib.h>

static int x = 1;
static int *two_callers, *cleared_below, *by_callback, *escaped, *by_address, *unchecked, *one_path,
           *never_called;

static int read_two(void) { return *two_callers; }

static void clear(void) { cleared_below = NULL; }
static void clear_above(void) { clear(); }

static int compare(const void *a, const void *b) {
    by_callback = NULL;
    return *(const int *)a - *(const int *)b;
}

void keep(int **where);   // Another file: may store, and later clear, through `where`
void later(void);

static int use_by_address(void) { return *by_address; }
int (*use_it)(void) = use_by_address;

static void set_unchecked(void) { unchecked = malloc(sizeof(int)); }
static void set_one_path(int c) { if (c) one_path = &x; }

static int dead(void) { return *never_called; }

int main(int argc, char **argv) {
    (void)argv;
    int r = read_two();                 // Before it is set
    two_callers = &x;
    r += read_two();

    cleared_below = &x;
    clear_above();
    r += *cleared_below;

    int v[2] = { 2, 1 };
    by_callback = &x;
    qsort(v, 2, sizeof(int), compare);
    r += *by_callback;

    keep(&escaped);
    if (escaped) {
        later();
        r += *escaped;
    }

    by_address = &x;
    r += use_by_address();

    set_unchecked();
    r += *unchecked;

    set_one_path(argc > 1);
    r += *one_path;
    return r;
}
