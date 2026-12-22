// expect-error: use of moved pointer `buf`
// expect-error: dereference of `item`, which may be null
// expect-note: `make_item()` returns null when the allocation fails
// A function of the file that returns new memory is an allocator, and its result is checked as
// that of `malloc` is: handing it to a function that frees it moves it, and if the allocator
// may return null, its caller must check.
#include <stdlib.h>

static void *xmalloc(size_t size) {
    void *p = malloc(size ? size : 1);
    if (!p) exit(1);
    return p;
}

static void release(void *p) {
    free(p);
}

static int *make_item(int value) {
    int *item = malloc(sizeof *item);
    if (item) *item = value;
    return item;
}

int use_after_release(void) {
    char *buf = xmalloc(16);
    buf[0] = 'a';
    release(buf);
    return buf[0];
}

int unchecked(void) {
    int *item = make_item(5);
    int v = *item;
    free(item);
    return v;
}

int main(void) {
    return use_after_release() + unchecked();
}
