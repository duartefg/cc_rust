// expect-exit: 0
// The address of a local may be kept in heap memory or in a local array while the local
// exists. A pointer that a function frees may be copied and cast under other names.
#include <stdlib.h>

struct Holder { int *ip; };
struct Box { char *p; const char *view; };
struct State { int mode; char *text; };
struct Wrap { struct Holder *h; };

// Used, and freed, while `x` exists
static int in_heap(void) {
    struct Holder *h = malloc(sizeof *h);
    if (!h) return 1;
    int x = 3;
    h->ip = &x;
    int r = *h->ip;
    free(h);
    return r - 3;
}

// The slot is set again to a live local before it is read
static int reused(void) {
    int *arr[1];
    { int l = 1; arr[0] = &l; }
    int m = 2;
    arr[0] = &m;
    return *arr[0] - 2;
}

// Each pass stores a new address before reading it
static int in_loop(void) {
    int *slots[4], sum = 0;
    for (int i = 0; i < 4; i++) { int v = i; slots[i] = &v; sum += *slots[i]; }
    return sum - 6;
}

// The memory `h` comes from outlives the call, so the old value goes back before `x` is gone
static int put_back(struct Wrap *w) {
    struct Holder *h = w->h;
    int *old = h->ip, x = 7;
    h->ip = &x;
    int r = *h->ip;
    h->ip = old;
    return r - 7;
}

// Another name for a parameter the function frees: freeing either is fine
static void free_view(char *p) { const char *k = p; free((char *)k); }

static void close_state(void *file) { struct State *s = file; free(s->text); free(s); }

// zlib's `state = (gz_statep)file;` before handing `file` on
static int close_any(void *file) {
    struct State *s = (struct State *)file;
    int mode = s->mode;
    close_state(file);
    return mode;
}

int main(void) {
    struct Holder outer = { 0 };
    struct Wrap w = { &outer };
    char *p = malloc(4);
    if (!p) return 1;
    free_view(p);
    struct State *s = malloc(sizeof *s);
    if (!s) return 1;
    s->mode = 0;
    s->text = malloc(4);
    return in_heap() + reused() + in_loop() + put_back(&w) + close_any(s);
}
