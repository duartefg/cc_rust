// expect-error: use of dangling pointer stored in `h`: `local` is no longer in scope
// expect-error: use of dangling pointer stored in `slots`: `local` is no longer in scope
// expect-error: use of dangling pointer stored in `a`: `local` is no longer in scope
// expect-error: cannot return `h`: it holds the address of local variable `local`
// expect-error: cannot return reference to local variable `local` (dangling stack pointer)
// expect-error: dangling pointer: cannot store address of stack variable `local` into outliving pointer `h`
// expect-error: use of moved pointer `p0`
// expect-error: use of freed pointer `p1` (use-after-free)
// expect-error: double free of pointer `p2` (value already freed)
// The address of a local, kept in heap memory or a local array, read after the local is gone
// or returned; kept through a pointer to memory from elsewhere without being put back; and
// a pointer that the function frees, used through a copy after that.
#include <stdlib.h>

struct Holder { int *ip; };
struct Arr { int *items[2]; };
struct Box { char *p; const char *view; };
struct Wrap { struct Holder *h; };

void touch(const char *p);

int in_heap(void) {
    struct Holder *h = malloc(sizeof *h);
    if (!h) return 0;
    { int local = 1; h->ip = &local; }
    int r = *h->ip;
    free(h);
    return r;
}

int in_array(void) { int *slots[2]; { int local = 5; slots[0] = &local; } return *slots[0]; }

int in_struct_array(void) { struct Arr a; { int local = 5; a.items[0] = &local; } return *a.items[0]; }

struct Holder *returned(void) {
    struct Holder *h = malloc(sizeof *h);
    if (!h) return 0;
    int local = 2;
    h->ip = &local;
    return h;
}

int *through_array(void) { int local = 3; int *arr[1]; arr[0] = &local; return arr[0]; }

// `h` points to the caller's memory, which still holds `&local` after the function returns
void left_behind(struct Wrap *w) { struct Holder *h = w->h; int local = 1; h->ip = &local; }

// Stored, then freed: `out->view` is left dangling
void kept_then_freed(struct Box *out, char *p0) { const char *v = p0; out->view = v; free(p0); }

void freed_copy(char *p1) { char *k = p1; free(k); touch(p1); }

void freed_twice(char *p2) { char *k = (char *)p2; free(k); free(p2); }

int main(void) { return 0; }
