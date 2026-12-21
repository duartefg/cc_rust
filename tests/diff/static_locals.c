// `static` locals: they keep their value between calls, and only their block can name them.
#include <stdio.h>
#include <string.h>

int count = 1000;             // Not the ones inside functions
struct Point { int x, y; const char *name; };

int next_id(void) { static int count = 5; return count++; }
int other_id(void) { static int count; count += 10; return count; }
int blocks(int which) {
    static int n = 1;
    if (which) { static int n = 100; return ++n; }
    { static int n = 200; n += 7; if (n > 214) return n; }
    return ++n;
}
const char *name_of(int i) {
    static const char *const names[] = { "zero", "one", [3] = "three" };
    return names[i] ? names[i] : "?";
}
char *format(int n) {
    static char buf[32];
    snprintf(buf, sizeof buf, "<%d>", n);
    return buf;
}
int fib(int n) {
    static int memo[40], calls;
    calls++;
    if (n < 0) return calls;
    if (n < 2) return n;
    if (!memo[n]) memo[n] = fib(n - 1) + fib(n - 2);
    return memo[n];
}
int sum(int v) {
    static int total, *where = &total;    // Its address is a constant
    int *t = where;
    if (t) *t += v;
    return total;
}
struct Point *origin(void) { static struct Point p = { .y = 3, .name = "origin" }; p.x++; return &p; }
static int twice(int x) { return 2 * x; }
int apply(int x) { static int (*const fn)(int) = twice; return fn(x); }
struct Node { struct Node *next; int v; };
int ring(void) { static struct Node a, b = { &a, 2 }; static struct Node *head = &b; struct Node *h = head; return h ? h->v + (h->next == &a) : 0; }
int *cell(int i) { static int cells[3] = { 7, 8, 9 }; return &cells[i]; }
double decay(void) { static double v = 1.0 * 8; static float half = 0.5f; v *= half; return v; }

int main(void) {
    printf("%d ", next_id()); printf("%d ", next_id()); printf("%d ", next_id());
    printf("%d ", other_id()); printf("%d %d\n", other_id(), count);
    for (int i = 0; i < 3; i++) { printf("%d ", blocks(0)); printf("%d ", blocks(1)); }
    printf("\n%s %s %s %s\n", name_of(0), name_of(1), name_of(2), name_of(3));
    printf("%s ", format(42)); printf("%s\n", format(-7));
    printf("%d ", fib(30)); printf("%d\n", fib(-1));
    sum(4); sum(5);
    printf("%d\n", sum(6));
    origin();
    struct Point *p = origin();
    printf("%d %d %s\n", p->x, p->y, p->name);
    printf("%d %d\n", apply(21), ring());
    *cell(1) = 80; ++*cell(2);
    printf("%d %d %d\n", *cell(0), *cell(1), *cell(2));
    decay();
    printf("%g\n", decay());
    for (int i = 0; i < 3; i++) {
        static int seen, big[1000];
        static enum { LOW, HIGH = 9 } level = HIGH;
        big[i * 400] += ++seen;
        printf("%d %d %d ", seen, big[i * 400], level);
        level = LOW;
    }
    printf("\n");
    return 0;
}
