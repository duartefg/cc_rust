// Initializer lists for local variables: order, nesting, designators and left-out braces
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Point { int x, y; };
struct Line { struct Point from, to; const char *name; };
struct Mixed { char tag; double d; short s[3]; struct Point p; unsigned long big; float f; };
union Num { int i; double d; unsigned char bytes[8]; };
struct Value { int kind; union { long i; double d; struct { short a, b; } pair; }; int after; };
struct Text { char name[6]; int len; };
struct Flags { unsigned a : 3; unsigned : 5; int plain; };
enum Color { RED, GREEN, BLUE, COLORS };
typedef struct { int (*fn)(int, int); const char *name; } Op;
typedef int Grid[2][3];

static int add(int a, int b) { return a + b; }
static int sub(int a, int b) { return a - b; }
static struct Point make(int x, int y) { struct Point p = { x, y }; return p; }
static int sum(const int *a, int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i]; return s; }

static void show_ints(const char *what, const int *a, int n) {
    printf("%s:", what);
    for (int i = 0; i < n; i++) printf(" %d", a[i]);
    printf("\n");
}
static void show_bytes(const char *what, const char *a, int n) {
    printf("%s:", what);
    for (int i = 0; i < n; i++) printf(" %d", a[i]);
    printf("\n");
}

// Leaves junk where the next call's variables will be
static int dirty(void) { int junk[200]; for (int i = 0; i < 200; i++) junk[i] = -i - 1; return junk[7]; }

static void arrays(int n) {
    int a[] = { 1, 2, 3 };
    int part[6] = { 4, n, };
    int zero[4] = { 0 };
    int empty[3] = {};
    int far[] = { [2] = 5, 6, [0] = 7, 8, 9, [6] = n * 2 };
    printf("%zu %zu\n", sizeof(a) / sizeof(a[0]), sizeof far);
    show_ints("a", a, 3); show_ints("part", part, 6); show_ints("zero", zero, 4);
    show_ints("empty", empty, 3); show_ints("far", far, 7);
    int m[2][3] = { { 1, 2 }, { 3 } };
    int flat[2][3] = { 1, 2, 3, 4 };
    int mixed[][2] = { 1, 2, { 3 }, 4, 5, [4] = { 6 }, [3][1] = 7 };
    Grid g = { [1] = { [1] = 5 }, [0][2] = 9, 10 };
    show_ints("m", m[0], 6); show_ints("flat", flat[0], 6); show_ints("g", g[0], 6);
    printf("%zu\n", sizeof mixed);
    show_ints("mixed", mixed[0], 10);
    int big[300] = { [299] = 3, [10] = 1 };
    printf("%d %d %d\n", sum(big, 300), big[299], big[10]);
    const char *names[COLORS] = { [BLUE] = "blue", [RED] = "red", "green" };
    for (int i = 0; i < COLORS; i++) printf("%s ", names[i]);
    printf("\n");
    double ds[] = { 1, 2.5f, n / 2.0 };
    unsigned char uc[] = { 255, 1, 'a' };
    long ls[2] = { -1, 4000000000 };
    printf("%g %g %g %d %d %d %ld %ld\n", ds[0], ds[1], ds[2], uc[0], uc[1], uc[2], ls[0], ls[1]);
}

static void strings(void) {
    char s[] = "hello";
    char exact[5] = "hello";
    char pad[20] = "hi";
    char braces[] = { "in braces, and longer than eight" };
    char letters[] = { 'a', 'b', 0 };
    char none[9] = "";
    char nul[] = "a\0b\0";
    char lines[][6] = { "one", "two", { 'x' }, "three" };
    unsigned char u[4] = "\xff\x80";
    printf("%s %zu %s %zu %s %zu %s\n", s, sizeof s, pad, sizeof pad, braces, sizeof braces, letters);
    show_bytes("exact", exact, 5); show_bytes("pad", pad, 20); show_bytes("none", none, 9);
    show_bytes("nul", nul, (int)sizeof nul);
    printf("%zu %s %s %s %s %d %d %d\n", sizeof lines, lines[0], lines[1], lines[2], lines[3], u[0], u[1], u[2]);
    s[0] = 'j';
    printf("%s %zu %zu\n", s, sizeof "a\0b", strlen("a\0b"));
    const char *raw = "x\0y";
    printf("%d %d\n", raw[1], raw[2]);
}

static void structs(int n) {
    struct Point p = { 1, 2 }, q = { .y = n }, r = { .y = 1, .x = 2 };
    printf("%d %d %d %d %d %d\n", p.x, p.y, q.x, q.y, r.x, r.y);
    struct Line l = { p, { .y = 8 }, "l" }, f = { 1, 2, 3, 4, "flat" }, c = { make(5, 6), q };
    struct Line o = { .from = p, .from.y = 77, .to.x = 3, 4, "after" };
    struct Line w = { .to.y = 9, .to = { 1 } };
    printf("%d %d %d %d %s\n", l.from.x, l.from.y, l.to.x, l.to.y, l.name);
    printf("%d %d %d %d %s\n", f.from.x, f.from.y, f.to.x, f.to.y, f.name);
    printf("%d %d %d %d %d\n", c.from.x, c.from.y, c.to.x, c.to.y, c.name == NULL);
    printf("%d %d %d %d %s\n", o.from.x, o.from.y, o.to.x, o.to.y, o.name);
    printf("%d %d %d %d\n", w.from.x, w.from.y, w.to.x, w.to.y);
    struct Mixed m = { 'q', 1.5, { 1, [2] = 3 }, .big = 1ul << 40, 2.5f };
    printf("%c %g %d %d %d %d %d %lu %g\n", m.tag, m.d, m.s[0], m.s[1], m.s[2], m.p.x, m.p.y, m.big, m.f);
    struct Point ps[] = { { 1, 2 }, p, 5, 6, q, { .y = 3 }, [6].y = 4 };
    printf("%zu\n", sizeof ps / sizeof *ps);
    for (int i = 0; i < 7; i++) printf("(%d,%d)", ps[i].x, ps[i].y);
    printf("\n");
    struct Text t[] = { "ab", 2, { "abcdef", 6 }, { .name = "xyz", .name[1] = 'Q', .len = 3 } };
    printf("%s %d %.6s %d %s %d\n", t[0].name, t[0].len, t[1].name, t[1].len, t[2].name, t[2].len);
    struct Flags fl = { 0, 7 };
    printf("%d\n", fl.plain);
    struct { int a; struct { int b, c; } in; } anon = { 1, { 2, 3 } };
    printf("%d %d %d\n", anon.a, anon.in.b, anon.in.c);
    int one = { 5 }, none = {};
    printf("%d %d\n", one, none);
}

static void unions(void) {
    union Num a = { 5 }, b = { .d = 1.5 }, c = { .bytes = { 1, 2 } }, d = { .i = 3, .d = 2.5 };
    printf("%d %g %d %g\n", a.i, b.d, c.i, d.d);
    struct Value v[] = { { 1, { 42 }, 7 }, { 2, .d = 2.5, 8 }, { 3, .pair = { 4, 5 }, .after = 9 },
                         { 4, .pair.a = 1, .pair.b = 2 }, 5, 6, 7 };
    printf("%zu %ld %d %g %d %d %d %d\n", sizeof v / sizeof *v, v[0].i, v[0].after, v[1].d, v[1].after,
           v[2].pair.a, v[2].pair.b, v[2].after);
    printf("%d %d %d %ld %d\n", v[3].pair.a, v[3].pair.b, v[4].kind, v[4].i, v[4].after);
}

static void tables(void) {
    Op ops[] = { { add, "add" }, { .name = "sub", .fn = sub } };
    int (*raw[])(int, int) = { add, sub, add };
    for (int i = 0; i < 2; i++) printf("%s %d\n", ops[i].name, ops[i].fn(9, 4));
    printf("%d %zu\n", raw[1](1, 2), sizeof raw);
    int x = 3, y = 4;
    int *ptrs[] = { &x, &y };
    *ptrs[0] += *ptrs[1];
    printf("%d %d\n", *ptrs[0], *ptrs[1]);
}

static int loops(void) {
    int total = 0;
    for (int i = 0; i < 4; i++) {
        int a[4] = { i, [3] = i > 1 && i < 3 };   // Cleared on every round
        struct Point p = { .y = a[0] ? a[3] : -1 };
        total = total * 3 + a[0] + a[1] + a[3] + p.x + p.y;
        a[1] = 100; p.x = 50;
    }
    for (struct Point p = { 3 }; p.x > 0; p.x--) total += p.y + 1;
    switch (total & 1) { case 0: { int k[2] = { 1, 2 }; total += k[1]; break; } default: total++; }
    return total;
}

static int owned(void) {
    struct { char *buf; int n; } s = { malloc(8), 8 };
    if (!s.buf) return 1;
    strcpy(&s.buf[0], "heap");
    printf("%s %d\n", s.buf, s.n);
    return 0;
}

int main(void) {
    dirty(); arrays(10);
    dirty(); strings();
    dirty(); structs(20);
    dirty(); unions();
    dirty(); tables();
    dirty();
    printf("%d\n", loops());
    return owned();
}
