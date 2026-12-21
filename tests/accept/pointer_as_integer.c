// expect-exit: 42
// The address of an owned pointer as an integer: the pointer is neither moved nor
// borrowed, and still freed.
#include <stdint.h>
#include <stdlib.h>

struct Flags { unsigned busy : 1, count : 5; char *name; };

int main(void) {
    int *p = malloc(sizeof(int));
    uintptr_t before = (uintptr_t)p;    // Also for a pointer that may be null
    if (!p) return 1;
    *p = 40;
    int ok = (uintptr_t)p == before && before % 4 == 0;
    const int *r = p;
    ok += (long)r == (long)p;
    struct Flags f = { 1, 3, malloc(2) };
    f.count++;                           // Next to an owned pointer
    if (!f.name) return 1;
    f.name[0] = 1;
    return *p + ok + (f.count == 4) - f.busy;
}
