// expect-error: use of `p` after `t->data`, which it was copied from, was freed
// expect-error: use of `e` after `t->data`, which it was copied from, was freed
// expect-error: use of `q` after `t->data`, which it was copied from, was freed
// expect-error: use of `r` after `t->data`, which it was copied from, was freed
// expect-error: use of `t->data` after it was freed
// expect-error: `t->data` is freed twice
// expect-error: use of `t->next` after it was freed
// expect-error: `half` uses or frees `t->data` after it was freed
// expect-error: `sum` uses or frees `v->data` after it was freed
// expect-error: `outer` uses or frees `w->data` after it was freed
// expect-note: the memory of `t->data` is freed or moved here
// `t` belongs to the caller, but the memory behind its members can be freed here too
#include <stdlib.h>
struct Table { int *data; int len; struct Table *next; };
static int *first(struct Table *t) { return t->data; }
static void drop(struct Table *t) { free(t->data); t->data = NULL; }
static void clear(struct Table *t) { drop(t); }
static void half(struct Table *t) { free(t->data); }
static void push(struct Table *t) { t->data = realloc(t->data, 64); if (!t->data) exit(1); }
int through_calls(struct Table *t) { int *p = first(t); clear(t); return *p; }
int moved(struct Table *t) { int *e = &t->data[1]; push(t); return *e; }
int directly(struct Table *t) { int *q = t->data; free(t->data); return *q; }
int on_both_paths(struct Table *t, int c) { int *r = t->data; if (c) free(t->data); else clear(t); return *r; }
int read_again(struct Table *t) { half(t); return t->data[0]; }
void twice(struct Table *t) { half(t); free(t->data); }
int next(struct Table *t) { free(t->next); return t->next->len; }
static int sum(const struct Table *t) { int n = 0; if (t->data) n = t->data[0]; return n + t->len; }
static void outer(struct Table *t) { t->len = 0; half(t); }
static void link(struct Table *t, struct Table *to) { t->next = to; }
void again(struct Table *t) { half(t); half(t); }
int used(struct Table *v) { half(v); return sum(v); }
void other_member(struct Table *w) { free(w->data); link(w, NULL); outer(w); }
int main(void) { return 0; }
