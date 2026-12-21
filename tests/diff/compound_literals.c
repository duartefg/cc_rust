// Compound literals, constant `?:` as in <math.h>, and `(char *)NULL` in initializers.
#include <math.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>

struct Point { int x, y; };
struct Shape { const char *name; struct Point at; int tags[3]; };
typedef struct { int (*fn)(int); void *data; } Callback;

struct Point *origin = &(struct Point){ 3, 4 };
int *primes = (int[]){ 2, 3, 5, 7 };
struct Shape list[] = { { "a", (struct Point){ 1, 2 }, { 9 } }, (struct Shape){ .name = "b", .tags = { 1, 2, 3 } } };
static char *nothing = (char *)NULL;
const struct { int *p; } table[2] = { { &(int){ 11 } }, { (int[2]){ [1] = 5 } } };

static int twice(int x) { return 2 * x; }
static int dot(struct Point a, struct Point b) { return a.x * b.x + a.y * b.y; }
static int sum(const int *v, size_t n) { int t = 0; for (size_t i = 0; i < n; i++) t += v[i]; return t; }
static int norm(const struct Point *p) { return p->x * p->x + p->y * p->y; }
static struct Point make(int x) { return (struct Point){ x, .y = x + 1 }; }

int main(void) {
    struct Point *o = origin;
    int *pr = primes;
    if (!o || !pr) return 1;
    printf("%d %d %d %s %d\n", o->x, pr[3], list[0].at.y, list[1].name, list[1].tags[2]);
    printf("%d %d %d\n", nothing == NULL, *table[0].p, table[1].p[1]);
    struct Point p;
    p = (struct Point){ 5, 6 };
    p = (struct Point){ p.y, p.x };
    printf("%d %d\n", p.x, p.y);
    printf("%d %d\n", dot((struct Point){ 1, 2 }, (struct Point){ .y = 3 }), sum((int[]){ 1, 2, 3, 4 }, 4));
    printf("%d %d %d\n", norm(&(struct Point){ 3, 4 }), (struct Point){ 7, 8 }.y, ((int[]){ 4, 5, 6 })[1]);
    Callback cbs[2];
    cbs[0] = (Callback){ twice, &p };
    cbs[1] = (Callback){ 0 };
    printf("%d %d\n", cbs[0].fn(21), cbs[1].fn == NULL);
    int *q = &(int){ 9 };
    ++*q;
    char *s = (char[]){ "hello" };
    s[0] = 'j';
    printf("%d %s %zu %zu\n", *q, s, sizeof(int[]){ 1, 2, 3 }, sizeof((char[]){ "abcd" }));
    printf("%zu %zu %zu\n", sizeof (s)[0], sizeof (cbs)[0].data + 1, sizeof (p.x) * 2);
    int t = 0;
    for (int i = 0; i < 3; i++) {
        struct Point *w = &(struct Point){ i, 0 };    // Set again on each pass
        w->y += i;
        t += w->x + w->y + make(i).y;
    }
    printf("%d\n", t);
    double x = 0.0;
    float f = 1.5f;
    printf("%d %d %d\n", isnan(x) != 0, isnan(f) != 0, isinf(-1.0 / x) != 0);
    printf("%d %d\n", isfinite(x) != 0, signbit(-f) != 0);
    return 0;
}
