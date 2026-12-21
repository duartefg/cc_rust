// The comma operator, and the commas that are not it.
#include <stdio.h>
#include <stdlib.h>

struct Pair { int a, b; };
int trace(int n) { printf("<%d>", n); return n; }
int read_next(const char **s) { int c = **s; if (c) (*s)++; return c; }
int glob;
void set(int v) { glob = v; }
#define CHECK(cond) ((cond) ? (void)0 : (void)(printf("failed\n"), exit(1)))

int main(void) {
    int x = (trace(1), trace(2), trace(3));
    printf(" %d\n", x);
    int i, j;
    for (i = 0, j = 5; i < j; i++, j--) printf("%d,%d ", i, j);
    printf("\n");
    x = 1, x = x + 1, x *= 5;             // Lower than `=`
    printf("%d\n", x);
    int y = (x = 3, x * x);
    printf("%d %d\n", x, y);
    trace((1, 2)), printf("\n");
    int a[2] = { (1, 2), 3 };
    printf("%d %d %d\n", a[0], a[1], a[0, 1]);
    const char *s = "words";
    int c, n = 0;
    while (c = read_next(&s), c != 0) n = n * 31 + c;
    printf("%d\n", n);
    if (i = 0, j = 7, i < j) printf("yes\n");
    printf("%d\n", (set(4), glob) + (set(5), 1));
    printf("%d\n", x > 2 ? i = 8, i + 1 : 0);
    char text[10] = "abc";
    printf("%d %d %s\n", (int)sizeof((0, text)), (int)sizeof(0, 'a'), (0, text));
    struct Pair p = { 1, 2 }, q = { 3, 4 };
    printf("%d\n", (p, q).b);
    p = (i++, q);
    printf("%d %d\n", p.a, p.b);
    double d = (1, 2.5);
    unsigned char narrow = (0, 300);
    printf("%g %d\n", d, narrow);
    int *ptr = (i = 1, &a[i]);
    printf("%d\n", *ptr);
    char *m;
    if (m = malloc(4), !m) return 1;
    m[0] = 'k';
    printf("%c\n", m[0]);
    free(m);
    CHECK(x == 3);
    switch (i, 2) { case 2: printf("two\n"); }
    do i++, j++; while (i < 3);
    printf("%d %d\n", i, j);
    return (void)x, 7;
}
