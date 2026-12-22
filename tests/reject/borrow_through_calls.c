// expect-error: cannot borrow `a` as mutable more than once at a time
// expect-error: cannot borrow `b` as mutable because it is also borrowed as shared
// expect-error: `buf` does not live long enough
// expect-error: `config` does not live long enough
// expect-error: `inner` does not live long enough
// expect-error: cannot assign to `n` because it is borrowed
// expect-error: cannot assign to `p` because it is borrowed
// expect-error: cannot assign to `q` because it is borrowed
// expect-error: cannot assign to `r->x` because it is borrowed
// expect-error: cannot borrow `*w` as mutable more than once at a time
// expect-error: cannot borrow `*s` as mutable because it is also borrowed as shared
// expect-error: cannot borrow `t` as mutable because it is also borrowed as shared
// expect-error: cannot borrow `u` as mutable because it is also borrowed as shared
// What a function returns may point into its arguments, or to what they lead to.
#include <stdlib.h>
struct Vec { int *data; int len; };
struct Pair { int x, y; };
struct Box { char *p; };
struct Parser;
int *vec_at(struct Vec *v, int i);
void vec_push(struct Vec *v, int n);
struct Parser *new_parser(struct Pair *config);
int parse(struct Parser *p);
static int *at(struct Vec *v, int i) { return v->data + i; }
static void push(struct Vec *v, int n) { v->data = realloc(v->data, 64); if (!v->data) exit(1); v->data[v->len++] = n; }
static char *via_box(struct Box *box, char *s) { box->p = s; return box->p; }
static int *same(int *p) { return p; }
static void clear(struct Vec *v) { free(v->data); v->data = NULL; }

int other_file(struct Vec a) { int *e = vec_at(&a, 0); vec_push(&a, 4); return *e; }
int this_file(struct Vec b) { int *e = at(&b, 0); push(&b, 4); return *e; }
int stored(struct Box *box) {
    char *s;
    { char buf = 'x'; s = via_box(box, &buf); }
    return *s;
}
int captured(void) {
    struct Parser *p;
    { struct Pair config = { 1, 2 }; p = new_parser(&config); }
    return parse(p);
}
int passed_on(void) {
    int *p;
    { int inner = 1; p = same(&inner); }
    return *p;
}
int written(void) { int n = 1; int *p = same(&n); n = 2; return *p; }
// The old memory is lost, or freed, when its owner is set again
int owner(int *other) {
    int *p = malloc(sizeof(int));
    if (!p) return 1;
    *p = 1;
    const int *view = p;
    p = other;
    return *view;
}
int maybe_owner(int *other, int c) {
    int *q = other;
    if (c) { q = malloc(sizeof(int)); if (!q) return 1; *q = 1; }
    const int *view = q;
    q = other;
    return *view;
}
int same_member(struct Pair *r) { int *x = &r->x; r->x = 2; return *x; }
int whole(struct Vec *w) { int **d = &w->data; int *e = *d; clear(w); return *e; }
int lent(struct Vec *s) { const struct Vec *view = s; clear(s); return view->data[0]; }
// Pointers kept in arrays
struct Table { char *names[4]; struct { int *p; } rows[2]; };
static char *name(struct Table *t, int i) { return t->names[i]; }
static int *row(struct Table *t, int i) { return t->rows[i].p; }
static void reset(struct Table *t) { free(t->names[1]); free(t->rows[1].p); t->names[1] = NULL; t->rows[1].p = NULL; }
char array(struct Table t) { char *s = name(&t, 1); reset(&t); return *s; }
int struct_array(struct Table u) { int *r = row(&u, 1); reset(&u); return *r; }
int main(void) { return 0; }
