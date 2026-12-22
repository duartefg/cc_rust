// expect-error: cannot move out of `a` because `*a` is borrowed
// expect-error: cannot move out of `b` because `*b` is borrowed
// expect-error: cannot move out of `c` because `*c` is borrowed
// expect-error: cannot move out of `d` because `*d` is borrowed
// expect-error: cannot free `e` because `*e` is borrowed
// expect-error: use of freed pointer `t` (use-after-free)
// expect-error: cannot move out of `f` because `*f` is borrowed
// A pointer may not go to a function that might free it while a pointer into the same
// memory is still used. See the accepted case in tests/accept/move_after_guess.c.
#include <stdlib.h>
#include <string.h>
struct Doc { int n; };
char *text_of(const struct Doc *d);
struct Doc *make_doc(void);
void finish(struct Doc *d);
void finish_text(char *s);
static void destroy(struct Doc *d) { free(d); }

// `view` points into `*a` for certain
char certain(char *a) { const char *view = a; finish_text(a); return view[0]; }
char computed(char *b) { char *dot = strchr(b, '.'); finish_text(b); return dot ? dot[0] : 0; }
// This function owns the memory
char owned(void) {
    struct Doc *c = malloc(sizeof(struct Doc));
    if (!c) return 0;
    c->n = 1;
    char *t = text_of(c);
    finish(c);
    return t[0];
}
// `destroy` is known to free it
char known(struct Doc *d) { char *t = text_of(d); destroy(d); return t[0]; }
char freed(struct Doc *e) { char *t = text_of(e); free(e); return t[0]; }
// One of the two is certain
char either(char *f, int n) {
    const char *view = f;
    if (n) view = text_of((const struct Doc *)f);
    finish_text(f);
    return view[0];
}
int main(void) { return 0; }
