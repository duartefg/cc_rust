// expect-error: dereference of `cleared`, which may be null
// expect-error: dereference of `exposed`, which may be null
// expect-error: dereference of `from_malloc`, which may be null
// expect-error: dereference of `chained`, which may be null
// expect-error: dereference of `shared`, which may be null
// expect-error: dereference of `pointed`, which may be null
// expect-error: dereference of `empty`, which may be null
// A global pointer needs a check unless it is `static`, starts out set, and nothing in this
// file can make it null.
#include <stdlib.h>
static int n = 1;
static int *cleared = &n, *exposed = &n, *from_malloc = &n, *chained = &n, *pointed = &n, *empty;
int *shared = &n;
int **where = &pointed;
void reset(int c) { int *p = &n; if (c) p = NULL; cleared = p; }
void expose(void (*f)(int **)) { f(&exposed); }
void grow(void) { from_malloc = malloc(4); }
void chain(void) { chained = cleared; }
void set(void) { empty = &n; }

int a(void) { return *cleared; }
int b(void) { return *exposed; }
int c(void) { return *from_malloc; }
int d(void) { return *chained; }
int e(void) { return *shared; }
int f(void) { return *pointed; }
int g(void) { return *empty; }
int main(void) { return 0; }
