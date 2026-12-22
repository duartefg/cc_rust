// expect-error: use of moved pointer `a`
// expect-error: use of moved pointer `b`
// expect-error: use of moved pointer `c`
// expect-error: use of moved pointer `d`
// New memory holding the parameter keeps it within the parameter's memory only if nothing else
// gets that memory: not a global, a function that may keep it, the caller through the result,
// or the memory of another parameter.
#include <stdlib.h>

struct Outer;
struct Inner { struct Outer *back; };
struct Outer { struct Inner *in; };

struct Inner *g_inner;
void keep(struct Inner *s);

static int into_global(struct Outer *o) {
    struct Inner *s = malloc(sizeof *s);
    if (!s) return -1;
    s->back = o;
    g_inner = s;
    return 0;
}

static int into_unknown(struct Outer *o) {
    struct Inner *s = malloc(sizeof *s);
    if (!s) return -1;
    s->back = o;
    keep(s);
    return 0;
}

static struct Inner *returned(struct Outer *o) {
    struct Inner *s = malloc(sizeof *s);
    if (!s) return 0;
    s->back = o;
    return s;
}

static int into_other(struct Outer *o, struct Outer *other) {
    struct Inner *s = malloc(sizeof *s);
    if (!s) return -1;
    s->back = o;
    other->in = s;
    return 0;
}

static struct Outer *make(void) {
    struct Outer *o = malloc(sizeof *o);
    if (!o) exit(1);
    o->in = 0;
    return o;
}

static struct Outer other;

void global_case(void) { struct Outer *a = make(); into_global(a); free(a); }
void unknown_case(void) { struct Outer *b = make(); into_unknown(b); free(b); }
void returned_case(void) { struct Outer *c = make(); g_inner = returned(c); free(c); }
void other_case(void) { struct Outer *d = make(); into_other(d, &other); free(d); }

int main(void) { return 0; }
