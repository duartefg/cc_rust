// expect-exit: 42
// also-compile: parts/files_together_lib.c
// Compiled together, the files see what each other's functions do: an allocator's result is
// owned and freed where it is no longer used, and arguments that a function only reads or
// returns stay with the caller. A `static` function of the other file is not this file's.
#include <stdlib.h>
#include <string.h>

struct Item {
    int value;
    char *name;
};

char *make_buffer(size_t n);
struct Item *new_item(int value);
int item_value(struct Item *it);
char *skip_spaces(char *s);
void release_buffer(char *p);

// Only looks at what it gets, unlike the `release` of the other file
static void release(char *p) {
    (void)p;
}

int main(void) {
    char *buf = make_buffer(16);
    strcpy(buf, "  hi");
    char *word = skip_spaces(buf);
    int n = (int)strlen(word);   // 2
    release(buf);
    buf[0] = 'x';                // `release` here does not free it
    struct Item *it = new_item(40);
    int v = item_value(it);      // `it` is still ours, and freed at the end
    char *other = make_buffer(4);
    release_buffer(other);       // Given up
    return v + n;
}
