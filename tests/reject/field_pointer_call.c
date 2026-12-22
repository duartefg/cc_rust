// expect-error: cannot move out of `state` because `*state` is borrowed
// expect-error: cannot move out of `state` because `*state` is borrowed
// expect-error: cannot move out of `state` because `*state` is borrowed
// A pointer to a field of the caller's memory may dangle after a call that is given that
// memory, if the call may free it, may keep it where something else could free it, or is
// not known.
#include <stdlib.h>

struct Stream { int avail; };
struct State { struct Stream strm; };

struct State *g_state;
void unknown(struct State *state);

static void destroy(struct State *state) { free(state); }
static void stash(struct State *state) { g_state = state; }

static int freed(struct State *state) {
    struct Stream *strm = &state->strm;
    destroy(state);
    return strm->avail;
}

static int kept(struct State *state) {
    struct Stream *strm = &state->strm;
    stash(state);
    return strm->avail;
}

static int not_known(struct State *state) {
    struct Stream *strm = &state->strm;
    unknown(state);
    return strm->avail;
}

int main(void) {
    struct State s = { { 1 } };
    return freed(&s) + kept(&s) + not_known(&s);
}
