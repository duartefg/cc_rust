// Initializer lists and address constants for globals
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct Point { int x, y; };
struct Node { int value; struct Node *next; };
struct List { struct List *next, *prev; };
struct Option { const char *name; int has_arg; int *flag; int val; };
struct Rec { char tag; short s; double d; char text[5]; float f[2]; const char *more[2]; unsigned long u; };
union Num { long i; double d; char text[8]; };
enum Color { RED, GREEN, BLUE, COLORS };

static int add(int a, int b) { return a + b; }
static int sub(int a, int b) { return a - b; }
static int neg(int a) { return -a; }

int primes[] = { 2, 3, 5, 7, 11, 13 };
const int sparse[10] = { [7] = 1, 2, [1] = 3 };
int zeros[100] = { 0 };
static const int matrix[2][3] = { { 1, 2, 3 }, 4, 5, 6 };
char greeting[] = "hello, world";
char exact[3] = "abc";
char padded[16] = "x\ty\"\\";
const char nuls[] = "a\0b\0\0";
const char *const color_names[COLORS] = { [GREEN] = "green", [RED] = "red", [BLUE] = "blue" };
const char *split[] = { "first" " half", "", "\0hidden" };
struct Point origin = { 0, 0 }, corner = { .y = -5 };
struct Point path[] = { { 1, 2 }, { 3, 4 }, [3] = { 7, 8 } };
struct Rec rec = { 'r', -2, 2.5, "text", { 1, 0.5f }, { "m0", "m1" }, 0xFFFFFFFFFFFFFFFF };
struct Rec partial = { .text = "ab", .text[3] = 'z', .more[1] = "only" };
union Num nums[] = { { 7 }, { .d = 1.5 }, { .text = "chars" } };
int one = { 41 + 1 };
double ds[] = { 1, 1.0 / 4, -0.0, sizeof(int) };
short shorts[3] = { -1, 40000 - 65536, 'c' };

int verbose;
struct Option options[] = {
    { "verbose", 0, &verbose, 1 },
    { "output", 1, 0, 'o' },
    { 0, 0, 0, 0 },
};
struct Node third = { 3, NULL }, second = { 2, &third }, first = { 1, &second };
struct List head = { &head, &head };
int *into = &primes[2], *end = primes + 6, *back = &primes[5] - 1, *field = &path[1].y;
const char *middle = &greeting[7], *start = greeting, *deep = &rec.text[1];
void *generic[] = { primes, &origin, greeting + 1, (void *)&verbose };
int (*const table[])(int, int) = { add, sub, &add };
const struct { const char *name; int (*fn)(int, int); int (*un)(int); } ops = { "ops", sub, neg };
void (*handler)(int) = SIG_IGN;
int (*rows)[3];
extern int later[3];
static int use_later(void) { return later[2]; }
int later[] = { 1, 2, 3 };
int tail_after = 77;

int main(void) {
    for (size_t i = 0; i < sizeof primes / sizeof primes[0]; i++) printf("%d ", primes[i]);
    for (int i = 0; i < 10; i++) printf("%d", sparse[i]);
    printf(" %d %zu\n", zeros[99], sizeof greeting);
    for (int i = 0; i < 2; i++) for (int j = 0; j < 3; j++) printf("%d ", matrix[i][j]);
    printf("%s %.3s %s %zu %d %d\n", greeting, exact, padded, sizeof nuls, nuls[1], nuls[2]);
    for (int i = 0; i < COLORS; i++) printf("%s ", color_names[i]);
    printf("%s|%s|%s|%c\n", split[0], split[1], split[2], split[2][1]);
    printf("%d %d %d %d\n", origin.x, origin.y, corner.x, corner.y);
    for (int i = 0; i < 4; i++) printf("(%d,%d)", path[i].x, path[i].y);
    printf(" %zu\n", sizeof path);
    printf("%c %d %g %s %g %g %s %s %lu\n", rec.tag, rec.s, rec.d, rec.text, rec.f[0], rec.f[1],
           rec.more[0], rec.more[1], rec.u);
    printf("%d %s %d %d %d %s %lu\n", partial.tag, partial.text, partial.text[2], partial.text[3],
           partial.more[0] == NULL, partial.more[1], partial.u);
    printf("%ld %g %s %d\n", nums[0].i, nums[1].d, nums[2].text, one);
    printf("%g %g %g %g %d %d %d\n", ds[0], ds[1], ds[2], ds[3], shorts[0], shorts[1], shorts[2]);
    for (int i = 0; options[i].name; i++) {
        int *flag = options[i].flag;
        if (flag) *flag = options[i].val;
        printf("%s %d %d\n", options[i].name, options[i].has_arg, options[i].val);
    }
    printf("%d\n", verbose);
    int total = 0;
    for (const struct Node *n = &first; n; n = n->next) total = total * 10 + n->value;
    printf("%d %d\n", total, head.next == &head && head.prev == head.next);
    int *a = into, *b = end, *c = back, *d = field;
    const char *m = middle, *s = start, *t = deep;
    if (!a || !b || !c || !d || !m || !s || !t) return 1;
    printf("%d %d %d %d %s %s %s\n", *a, b == &primes[6], *c, *d, m, s, t);
    printf("%d %d %d %d\n", generic[0] == (void *)primes, generic[1] == (void *)&origin,
           generic[2] == (void *)&greeting[1], generic[3] == (void *)&verbose);
    printf("%d %d %d\n", table[0](5, 3), table[1](5, 3), table[2](1, 1));
    printf("%s %d %d\n", ops.name, ops.fn(9, 2), ops.un(6));   // `const`: never null
    printf("%d %d %zu %d\n", handler == SIG_IGN, use_later(), sizeof later, tail_after);
    primes[0] = 1;
    greeting[0] = 'J';
    printf("%d %s\n", primes[0], greeting);
    return rows == NULL ? 0 : 1;
}
