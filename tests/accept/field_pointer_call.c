// expect-exit: 0
// A pointer to a field of memory that came from the caller stays valid across a call that is
// given the memory, if the call neither frees nor keeps the pointer, as zlib's
// `strm = &state->strm; gz_init(state); strm->avail_in = 0;` does. The call may change the
// field, and may free other memory, such as the buffer it replaces.
#include <stdlib.h>

struct Stream { int avail; int total; };
struct State { struct Stream strm; char *buf; int size; };

static int grow(struct State *state) {
    char *buf = malloc(64);
    if (!buf) return -1;
    free(state->buf);
    state->buf = buf;
    state->size = 64;
    state->strm.avail = 64;
    return 0;
}

static int write_some(struct State *state, int n) {
    struct Stream *strm = &state->strm;
    if (state->size == 0 && grow(state) == -1) return -1;
    strm->avail -= n;
    strm->total += n;
    return strm->avail;
}

int main(void) {
    struct State *state = malloc(sizeof *state);
    if (!state) return 1;
    state->strm.avail = 0;
    state->strm.total = 0;
    state->buf = NULL;
    state->size = 0;
    int left = write_some(state, 10);
    int total = state->strm.total;
    free(state->buf);
    free(state);
    return left == 54 && total == 10 ? 0 : 1;
}
