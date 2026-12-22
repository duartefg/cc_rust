// expect-error: dangling pointer: cannot store address of stack variable `h` into outliving pointer `s`
// expect-error: dangling pointer: cannot store address of stack variable `h` into outliving pointer `s`
// expect-error: dangling pointer: cannot store address of stack variable `h` into outliving pointer `s`
// expect-error: dangling pointer: cannot store address of stack variable `h` into outliving pointer `s`
// The address of a local left in the caller's memory: put back on some paths only, in
// another place, through a parameter that is set again, or not at all
#include <stddef.h>

struct handler { struct handler *previous; int status; };
struct state { struct handler *error_jump, *other, *slots[2]; };

void work(struct state *s);

int early_return(struct state *s, int fail) {
    struct handler h;
    h.previous = s->error_jump;
    s->error_jump = &h;
    if (fail) return -1;
    work(s);
    s->error_jump = h.previous;
    return 0;
}

void other_place(struct state *s) {
    struct handler h;
    h.previous = s->error_jump;
    s->error_jump = &h;
    work(s);
    s->other = h.previous;
}

void moved_on(struct state *s, struct state *next) {
    struct handler h;
    s->error_jump = &h;
    work(s);
    s->error_jump = NULL;
    s = next;
    s->error_jump = NULL;
}

void kept(struct state *s, int i) {
    struct handler h;
    s->slots[i] = &h;
    s->slots[1] = NULL;
}

int main(void) {
    return 0;
}
