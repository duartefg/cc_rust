// expect-error: dereference of `after_call`, which may be null
// expect-error: dereference of `after_store`, which may be null
// expect-error: dereference of `after_struct.p`, which may be null
// expect-error: dereference of `after_alias`, which may be null
// expect-error: dereference of `wrong_branch`, which may be null
// expect-error: dereference of `one_path`, which may be null
// expect-error: dereference of `other_member.q`, which may be null
// expect-error: dereference of `in_loop`, which may be null
// expect-error: dereference of `after_memset.p`, which may be null
// expect-error: dereference of `in_union.p`, which may be null
// expect-error: dereference of `between`, which may be null
// expect-error: call through `after_itself`, which may be null
// A null check of a global pointer ends when something may have changed the pointer: a
// function that may set it to null, a store through a pointer that may point to it (its
// address is taken), or a call through a pointer to a function that may.
#include <stdlib.h>
#include <string.h>
struct S { int *p, *q; };
int *after_call, *after_store, *after_alias, *wrong_branch, *one_path, *in_loop, *between;
int **alias_of = &after_alias;
struct S after_struct, other_member, after_memset;
union U { int *p; long n; } in_union;
void (*after_itself)(void);
void unknown(void) { after_call = in_loop = between = NULL; }
static void clear_itself(void) { after_itself = NULL; }
void (*clears_itself)(void) = clear_itself;

int a(void) { if (!after_call) return 0; unknown(); return *after_call; }
int b(int *p, int c) { if (!after_store) return 0; if (c) p = NULL; after_store = p; return *after_store; }
int c(struct S s) { if (!after_struct.p) return 0; after_struct = s; return *after_struct.p; }
int d(int **pp, int *p) { if (!after_alias) return 0; *pp = p; return *after_alias; }
int e(void) { if (wrong_branch) return 0; return *wrong_branch; }
int f(int c) { if (c && !one_path) return 0; return *one_path; }
int g(void) { if (!other_member.p) return 0; return *other_member.q; }
int h(void) { int s = 0; if (!in_loop) return 0; for (int i = 0; i < 3; i++) { s += *in_loop; unknown(); } return s; }
int i(void) { if (!after_memset.p) return 0; memset(&after_memset, 0, sizeof after_memset); return *after_memset.p; }
int j(void) { if (!in_union.p) return 0; in_union.n = 0; return *in_union.p; }
int k(void) { int ok = between != 0; unknown(); if (ok) return *between; return 0; }
void l(void) { if (!after_itself) return; after_itself(); after_itself(); }
int main(void) { return 0; }
