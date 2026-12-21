// `typeof`: the type of an expression, which is not evaluated, or of a type name
#include <stdio.h>
#include <string.h>

struct Pair { int first; char name[6]; const char *label; };
static short counter = 3;
static int table[4];
static int twice(int n) { return 2 * n; }

typedef __typeof__(counter) Counter;
typedef __typeof__(((struct Pair *)0)->name) Name;
typedef __typeof__(sizeof(0)) Size;
static __typeof__(table[0]) other = 9;
static __typeof__(twice) thrice;
static __typeof__(counter) grow(__typeof__(int *) p) { *p += counter; return counter; }
struct Holder { __typeof__(counter) c; __typeof__(struct Pair) pair; };

static int thrice(int n) { return 3 * n; }

int main(void) {
    int n = 1;
    __typeof__(n) a = 2, *p = &a;
    __typeof__(n++) b = 5;                         // `n` stays 1
    __typeof__(*p) c = *p;
    __typeof__(p) q = &c;
    const __typeof__(n) d = 4;
    __typeof__(int (*)(int)) f = twice;
    __typeof__(&twice) g = thrice;
    __typeof__(table) copy = { 1, 2, 3, 4 };
    __typeof__(int[3]) three = { 7, 8, 9 };
    __typeof__("abc") word = "xyz";
    unsigned char small = 200;
    __typeof__(small + 1) sum = small + 100;
    __typeof__(small) wrapped = small + 100;
    printf("%d %d %d %d %d %d\n", n, a, b, c, *q, d);
    printf("%d %d %zu %d %zu %s %zu\n", f(4), g(4), sizeof(copy), three[2], sizeof(three), word, sizeof(word));
    printf("%d %d %zu\n", sum, wrapped, sizeof(__typeof__(small)));
    Counter k = 70000 & 0xffff;
    Name name = "hello";
    Size size = (Size)-1;
    printf("%d %zu %s %zu %d\n", k, sizeof(Name), name, sizeof(size), size > 0);
    { long counter = 1; Counter still_short = 1; printf("%zu %zu\n", sizeof(counter), sizeof(still_short)); }
    int grown = grow(&n);
    printf("%d %d %d\n", other, grown, n);
    struct Holder h = { 1, { 2, "in", "out" } };
    __typeof__(h.pair) pair = h.pair;
    printf("%zu %d %s %s\n", sizeof(h), pair.first, pair.name, pair.label);
    printf("%zu %d\n", sizeof(__typeof__(h)), (__typeof__(small))300);
    for (__typeof__(n) i = 0; i < 2; i++) printf("%d ", i);
    printf("%zu\n", sizeof(__typeof__(__func__)));
    return 0;
}
