// `&((T *)0)->m`, the `offsetof` that older programs define for themselves (SQLite's shell
// among them): the member's offset, which reads nothing, also in constant expressions
#include <stdio.h>

typedef unsigned long size_t;
#define my_offsetof(ST, M) ((size_t)((char *)&((ST *)0)->M - (char *)0))
#define member_at(ST, M) ((size_t)&((ST *)0)->M)

struct spec { int version; char name[3]; struct { short x, y; } at; double scale; unsigned char row_count; };

static size_t limits[] = { my_offsetof(struct spec, at.y), member_at(struct spec, scale) };
_Static_assert(member_at(struct spec, name) == 4, "name follows version");

int main(int argc, char **argv) {
    (void)argv;
    size_t sz;
    switch (argc) {
    case 1: sz = my_offsetof(struct spec, row_count); break;
    default: sz = sizeof(struct spec); break;
    }
    char upto[my_offsetof(struct spec, scale)];
    printf("%zu %zu %zu %zu %zu\n", sz, limits[0], limits[1], sizeof upto, member_at(struct spec, at));
    return 0;
}
