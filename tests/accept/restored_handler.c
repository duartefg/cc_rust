// expect-exit: 42
// The address of a local may be stored in the caller's memory if the function puts the old
// value back before the local is gone, on every path: a chain of handlers, as Lua's
// `L->errorJmp = &lj; ...; L->errorJmp = lj.previous;`, also with `setjmp` and `longjmp`
#include <setjmp.h>
#include <stddef.h>

struct handler {
    struct handler *previous;
    jmp_buf jump;
    int status;
};

struct state {
    struct handler *error_jump;
    struct handler *slots[2];
    int depth;
};

static void fail(struct state *s, int status) {
    s->error_jump->status = status;
    longjmp(s->error_jump->jump, 1);
}

static void work(struct state *s, int n) {
    s->depth++;
    if (n == 3) fail(s, 7);
}

static int protected_call(struct state *s, int n) {
    struct handler h;
    h.status = 0;
    h.previous = s->error_jump;
    s->error_jump = &h;
    if (setjmp(h.jump) == 0) work(s, n);
    s->error_jump = h.previous;
    return h.status;
}

// The same through an array element, put back on both paths
static int in_slot(struct state *s, int early) {
    struct handler h;
    h.status = 2;
    s->slots[1] = &h;
    if (early) {
        s->slots[1] = NULL;
        return 1;
    }
    int status = s->slots[1]->status;
    s->slots[1] = NULL;
    return status;
}

int main(void) {
    struct state s = { NULL, { NULL, NULL }, 0 };
    int a = protected_call(&s, 1);   // 0
    int b = protected_call(&s, 3);   // 7
    int c = in_slot(&s, 0) + in_slot(&s, 1);   // 3
    return a + b + c + s.depth * 10 + (s.error_jump == NULL && s.slots[1] == NULL) * 10 + 2;
}
