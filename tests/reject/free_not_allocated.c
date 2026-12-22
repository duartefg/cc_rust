// expect-error: cannot free `p`: it points to a local variable, which was not allocated
// expect-error: cannot free `buf`: it is a local array, which was not allocated
// expect-error: cannot free the address of a global variable, which was not allocated
// expect-error: cannot free `s`: it points to a string literal, which was not allocated
// expect-error: cannot free `f`: it points to a function, which was not allocated
// expect-error: cannot free `q`: it points to a local variable, which was not allocated
// expect-error: cannot realloc `r`: it points to a global variable, which was not allocated
// expect-error: cannot free `t`: it points to a variable, a function or a string literal, which was not allocated
// `free` and `realloc` take only memory from `malloc`, `calloc` or `realloc`: not a local, a
// global, a function or a string literal, also through a cast, a member or pointer arithmetic.
#include <stdlib.h>

int counter;
char line[8];
static int one(int x) { return x; }
struct Rec { int id; int values[4]; };

void local(void) { int x = 0; int *p = &x; free(p); }
void array(void) { char buf[8] = ""; free(buf); }
void global(void) { free(&counter); }
void literal(void) { char *s = "text"; free(s); }
void function(void) { void *f = one; free(f); }
void member(void) { struct Rec rec = {0}; int *q = rec.values + 1; free(q); }
void resized(void) { char *r = line; r = realloc(r, 16); free(r); }
void either(int c) { int x = 0; int *t = c ? &x : &counter; free(t); }

int main(void) { return 0; }
