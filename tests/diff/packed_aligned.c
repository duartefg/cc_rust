// `__attribute__((packed))` and `aligned`: struct layouts, unaligned members, variables
// aligned further than the stack is, and structs holding them passed by value. The glibc
// headers come first: they must not make the attributes disappear.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdarg.h>
#include <sys/epoll.h>

struct Wire {
    char tag;
    int value;
    short port;
    double weight;
} __attribute__((packed));

struct __attribute__((__packed__)) Header { unsigned char kind; unsigned long id; struct Wire body; };

struct Mixed {
    char a;
    int packed_one __attribute__((packed));
    char b;
    int normal;
    char c;
    int both __attribute__((packed, aligned(2)));
};

struct Line { int data[3]; } __attribute__((aligned(64)));
struct Biggest { char c; } __attribute__((aligned));
struct Lanes { char c; long lane __attribute__((aligned(32))); char d; };
struct Bits { char a; int b : 20; int c : 20; char d; } __attribute__((packed));

typedef int unaligned_int __attribute__((aligned(1)));
typedef double wide_double __attribute__((__aligned__(sizeof(double) * 2)));
struct Aliases { char a; unaligned_int b; char c; wide_double d; };

enum __attribute__((packed)) Tiny { TINY_A, TINY_B = 255 };
enum Signed { SIGNED_A = -1, SIGNED_B = 300 } __attribute__((packed));

// GNU `[0]`, and the class of a `float` next to a `char` inside a union with a `long double`
struct Zero { char kind; long none[0]; char data[0]; short after; } __attribute__((packed));
union Overlap { long double wide; struct { char c; float f[2]; unsigned char d; } parts; };

struct Node { char pad; char *owned; } __attribute__((packed));

struct Line shared_line;
char buffer[5] __attribute__((aligned(128)));
extern int later __attribute__((aligned(64)));
int later = 7;

// The largest power of 2, up to `limit`, that divides an address
int alignment(const void *p, int limit) {
    unsigned char bytes[8];
    memcpy(bytes, &p, 8);
    int low = bytes[0] + 256 * bytes[1];
    int n = 1;
    while (n < limit && low % (n * 2) == 0) n = n * 2;
    return n;
}

double total(struct Wire w, struct Header h) {
    w.value += 1;
    return w.value + w.port + w.weight + (double)h.id + h.body.value;
}

struct Wire make_wire(int v) {
    struct Wire w;
    w.tag = 'w';
    w.value = v;
    w.port = 80;
    w.weight = v * 0.5;
    return w;
}

// More than six integers, so some arguments are on the stack behind an aligned struct
long spread(int a, struct Line line, long b, long c, long d, long e, long f, long g, long h) {
    printf("line at %d: %d %d\n", alignment(&line, 64), line.data[0], line.data[2]);
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}

int recurse(int n) {
    char block[3] __attribute__((aligned(256)));
    block[0] = (char)n;
    if (alignment(block, 256) != 256) return -1000;
    if (n == 0) return 0;
    return recurse(n - 1) + block[0];
}

double sum(int n, ...) {
    double wide __attribute__((aligned(32)));
    wide = 0;
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i++) wide += va_arg(ap, int) + va_arg(ap, double);
    va_end(ap);
    return alignment(&wide, 32) == 32 ? wide : -1;
}

int classify(int n) {
    int r = 0;
    switch (n) {
        case 1:
            r += 10;
            __attribute__((fallthrough));
        case 2:
            r += 100;
            break;
        default:
            r = -1;
    }
    return r;
}

int overlap(int a, union Overlap u, int b) { return a + u.parts.c * 10 + u.parts.d * 100 + b; }

int main(void) {
    printf("Wire %zu: %zu %zu %zu\n", sizeof(struct Wire), offsetof(struct Wire, value),
           offsetof(struct Wire, port), offsetof(struct Wire, weight));
    printf("Header %zu: %zu %zu\n", sizeof(struct Header), offsetof(struct Header, id),
           offsetof(struct Header, body.weight));
    printf("Mixed %zu: %zu %zu %zu\n", sizeof(struct Mixed), offsetof(struct Mixed, packed_one),
           offsetof(struct Mixed, normal), offsetof(struct Mixed, both));
    printf("%zu %zu %zu %zu\n", sizeof(struct Line), sizeof(struct Biggest), sizeof(struct Lanes),
           sizeof(struct Bits));
    printf("Aliases %zu: %zu %zu\n", sizeof(struct Aliases), offsetof(struct Aliases, b),
           offsetof(struct Aliases, d));
    printf("%zu %zu %d %d\n", sizeof(enum Tiny), sizeof(enum Signed), TINY_B, SIGNED_A);
    printf("epoll_event %zu %zu\n", sizeof(struct epoll_event), offsetof(struct epoll_event, data));

    enum Tiny tiny = TINY_B;
    enum Signed neg = SIGNED_A;
    printf("%d %d\n", tiny, neg);

    struct Header h;
    h.kind = 1;
    h.id = 1234567890123;
    h.body = make_wire(40);
    int *inside = &h.body.value;
    *inside += 2;
    printf("%g %d\n", total(make_wire(7), h), h.body.value);

    struct Line line;
    line.data[0] = 5; line.data[1] = 6; line.data[2] = 7;
    shared_line = line;
    char odd = 'x';
    char aligned_byte __attribute__((aligned(32))) = 'y';
    printf("%d %d %c%c\n", alignment(&line, 64), alignment(&aligned_byte, 32), odd, aligned_byte);
    printf("%d %d %d %d\n", alignment(&shared_line, 64), alignment(buffer, 128), alignment(&later, 64), later);
    printf("%ld\n", spread(1, shared_line, 2, 3, 4, 5, 6, 7, 8));
    printf("%d\n", recurse(5));
    printf("%g\n", sum(6, 1, .5, 2, .25, 3, .5, 4, .25, 5, .5, 6, 1.0));
    printf("%d %d %d\n", classify(1), classify(2), classify(3));

    union Overlap u;
    u.parts.c = 3;
    u.parts.d = 4;
    printf("%zu %d\n", sizeof(struct Zero), overlap(1, u, 2));

    struct Node node;
    node.pad = 1;
    node.owned = malloc(8);
    if (!node.owned) return 1;
    node.owned[0] = 'p';
    node.owned[1] = 0;
    printf("%s %d\n", node.owned, node.pad);
    return 0;
}
