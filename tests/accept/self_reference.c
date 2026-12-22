// expect-exit: 0
// A function may store its parameter in new memory that only the parameter's own memory
// holds, as zlib's `s = ZALLOC(strm, ...); s->strm = strm; strm->state = s;` does: the pointer
// stays in memory the caller owns, so the caller keeps it, and may free it afterwards.
#include <stdlib.h>
#include <string.h>

struct Outer;
struct Inner { struct Outer *back; int n; };
struct Outer { struct Inner *in; };

static int init(struct Outer *o) {
    struct Inner *s = malloc(sizeof *s);
    if (!s) return -1;
    memset(s, 0, sizeof *s);   // Returns `s`, which is not used
    s->back = o;
    s->n = 1;
    o->in = s;
    return 0;
}

static void destroy(struct Outer *o) {
    free(o->in);
    free(o);
}

int main(void) {
    struct Outer *o = malloc(sizeof *o);
    if (!o) return 1;
    o->in = 0;
    int r = init(o) == 0 && o->in->back == o ? 0 : 1;
    destroy(o);
    return r;
}
