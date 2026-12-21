// `?:` against gcc: grouping, result types, constant folding and which arm runs
#include <stdio.h>
#include <stdlib.h>

struct Pair { int a; double b; };

int calls = 0;
int noisy(int n) { calls += 1; return n; }
void bump(void) { calls += 100; }
void drop(void) { calls += 1000; }

int folded = 3 > 2 ? 10 : 20;
double mixed = 0 ? 1 : 2.5;
int sizes[sizeof(int) == 4 ? 6 : 1];
enum { ZERO, SAFE = ZERO ? 100 / ZERO : -1, BIT = (9) < 8 ? ((1 << (9)) << 8) : ((1 << (9)) >> 8) };

int classify(int n) { return n < 0 ? -1 : n == 0 ? 0 : n < 10 ? 1 : 2; }
int deref_or(const int *p, int other) { return p ? *p : other; }
const char *name(int c) { return c ? "yes" : "no"; }

int main(void) {
    for (int i = -1; i < 12; i += 4) printf("%d ", classify(i));
    printf("\n%d %.1f %zu %d %d\n", folded, mixed, sizeof(sizes) / sizeof(sizes[0]), SAFE, BIT);

    int n = 5;
    int *none = 0;
    printf("%d %d\n", deref_or(&n, 1), deref_or(none, 9));
    printf("%s %s\n", name(1), name(0));

    // Only the chosen arm is evaluated
    int r = n > 3 ? noisy(1) : noisy(2) + noisy(3);
    n > 100 ? bump() : drop();
    printf("%d %d\n", r, calls);

    // The common type of the arms
    unsigned int u = 1;
    char c = 'x';
    printf("%d %d\n", (n ? -1 : u) > 0, (n ? -1 : 1L) > 0);
    printf("%zu %zu %zu\n", sizeof(n ? c : c), sizeof(n ? 1 : 1.0), sizeof(n ? 1 : 1L));
    printf("%.2f %.2f\n", n ? 1 : 0.5, n ? 0.5f : 1);
    printf("%d\n", 1.5 ? 7 : 8);

    // Grouping
    int a = 1, b = 2;
    int g = a == 1 || b == 1 ? a + 10 : b + 10;
    int h = a ? b ? 3 : 4 : 5;
    int k;
    k = a > b ? a : b;
    printf("%d %d %d %d\n", g, h, k, a ? (b = 9) : 0);
    if (a > 5 ? b : !b) printf("wrong\n");
    if ((a ? 0 : 1) || (a && b ? 1 : 0)) printf("nested condition\n");

    struct Pair p, q;
    p.a = 1; p.b = 1.5;
    q.a = 2; q.b = 2.5;
    struct Pair chosen = n > 100 ? p : q;
    printf("%d %.1f %d %.1f\n", chosen.a, chosen.b, (n ? p : q).a, (n ? p : q).b);

    int arr[2];
    arr[0] = 4; arr[1] = 5;
    int *view = n ? arr : &n;
    printf("%d\n", view[1]);

    // Owned pointers move out of the chosen arm
    int *first = malloc(sizeof(int));
    if (!first) return 1;
    *first = 42;
    int *owner = n > 0 ? first : 0;
    if (owner) printf("%d\n", *owner);
    free(owner);
    return 0;
}
