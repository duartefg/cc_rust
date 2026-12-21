// expect-error: cannot borrow `x` as mutable more than once at a time
// expect-error: cannot borrow `y` as mutable more than once at a time
// expect-error: cannot borrow `t` as mutable because it is also borrowed as shared
// These calls look like harmless ones, but write through both pointers, or free memory
#include <stdlib.h>
struct Table { int *data; };
static void both(int *a, int *b) { *a += 1; *b += 1; }
static void set(int *p) { *p = 1; }
static void indirect(int *a, int *b) { set(a); set(b); }
static int *first(struct Table *t) { return t->data; }
static void drop(struct Table *t) { free(t->data); t->data = NULL; }
static void clear(struct Table *t) { drop(t); }
int f(void) { int x = 0; both(&x, &x); return x; }
int g(void) { int y = 0; indirect(&y, &y); return y; }
int h(struct Table t) { int *p = first(&t); clear(&t); return *p; }
int main(void) { return 0; }
