// `__attribute__((mode(...)))` picks an arithmetic type by size, and `extern` or a prototype
// in a block names something defined outside it
#include <stdio.h>

typedef unsigned int u16 __attribute__((__mode__(__HI__)));
typedef int s8 __attribute__((mode(QI)));
typedef int __attribute__((mode(DI))) s64;
typedef unsigned u64 __attribute__((mode(word)));
typedef double f32 __attribute__((mode(SF)));
typedef const int c16 __attribute__((mode(HI)));
struct Packet { u16 port; s8 ttl; unsigned flags __attribute__((mode(QI))); };

int counter = 5;
static const char *names[] = { "zero", "one", "two" };

static int bump(void) {
    extern int counter;
    int twice(int);                       // Defined further down
    counter++;
    return twice(counter);
}

static int shadow(void) {
    int counter = 100;
    {
        extern int counter;               // The global, not the local
        return counter;
    }
}

int twice(int n) { return 2 * n; }

int main(void) {
    u16 port = 70000;
    s8 small = 300;
    s64 big = 1L << 40;
    f32 f = 1.0 / 3;
    c16 c = -2;
    printf("%zu %u %zu %d %zu %ld %zu %zu %.7f %d\n", sizeof(port), port, sizeof(small), small, sizeof(big), big,
           sizeof(u64), sizeof(f), f, c);
    printf("%zu %d\n", sizeof(struct Packet), (int)(sizeof(((struct Packet *)0)->flags)));
    int a = 2, b __attribute__((mode(HI))) = 65537;
    printf("%d %d %zu\n", a, b, sizeof(b));
    int first = bump();
    int second = bump();
    printf("%d %d %d\n", first, second, counter);
    printf("%d\n", shadow());
    {
        extern int printf(const char *, ...);
        extern const char *names[3];
        int puts(const char *);
        puts(names[2]);
        printf("%s\n", names[1]);
    }
    return 0;
}
