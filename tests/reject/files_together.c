// also-compile: parts/files_together_lib.c
// expect-error: dereference of `it`, which may be null
// expect-note: `find_item()` returns null when the allocation fails
// expect-error: dereference of `table`, which may be null
// Compiled together, an allocator of the other file may return null as malloc may, and a
// function the other file calls may run before `table` is set, though `main` checks it first.
#include <stdlib.h>

struct Item {
    int value;
};

struct Item *find_item(int key);
void run_events(void);

int *table;

void on_event(void) {
    table[0]++;
}

int main(void) {
    struct Item *it = find_item(3);
    int v = it->value;
    run_events();
    table = calloc(4, sizeof(int));
    if (!table) return 1;
    on_event();
    int r = table[0] + v;
    free(table);
    return r;
}
