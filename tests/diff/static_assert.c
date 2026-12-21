// `_Static_assert` (and `static_assert` from <assert.h>) at file scope, in blocks and
// among struct members: each holds, so the program compiles and runs
#include <stdio.h>
#include <assert.h>
#include <stddef.h>
#include <limits.h>

enum { SLOTS = 4 };
_Static_assert(SLOTS * 2 == 8, "eight slots");
static_assert(sizeof(int) == 4, "int is 32 bits");
static int table[SLOTS * 3];
_Static_assert(sizeof(table) / sizeof(table[0]) == 12, "table size");

struct Header {
    unsigned char kind;
    _Static_assert(CHAR_BIT == 8, "bytes are 8 bits");
    unsigned short size;
    unsigned int id;
};
_Static_assert(offsetof(struct Header, id) == 4, "id after the padding");
_Static_assert(_Alignof(struct Header) == 4, "aligned as its int");

#define CHECK(c, m) do { _Static_assert((c), m); } while (0)

int main(void) {
    _Static_assert(sizeof(struct Header) == 8, "header is 8 bytes");
    int total = 0;
    for (int i = 0; i < SLOTS; i++) {
        static_assert(SLOTS > 0, "some slots");
        total += i;
    }
    CHECK(sizeof(long) == 8, "LP64");
    struct Local { long a; _Static_assert(1, "always"); };
    static_assert(sizeof(struct Local) == 8, "one long");
    table[2] = total;
    printf("%d %zu\n", table[2], sizeof(struct Header));
    return 0;
}
