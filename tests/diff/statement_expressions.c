// `({ ... })`: a block with a value, mostly in macros that use each argument once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

#define MAX(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ > b_ ? a_ : b_; })
#define SWAP(a, b) do { __typeof__(a) t_ = (a); (a) = (b); (b) = t_; } while (0)
#define container_of(ptr, type, member) ({ \
    const __typeof__(((type *)0)->member) *m_ = (ptr); \
    (type *)((char *)m_ - offsetof(type, member)); })
#define CHECK(p) __extension__ ({ if (!(p)) return -1; (p); })

struct Point { int x, y; };
struct Link { struct Link *next; };
struct Item { int value; struct Link link; };

static int calls;
static int next(void) { return ++calls; }
static int sum(int a, int b) { return a + b; }
static int first(const int *p) { return *CHECK(p); }

static int find(const int *all, int n, int wanted) {
    for (int i = 0; i < n; i++) {
        int hit = ({ if (all[i] < 0) continue; if (all[i] > 100) break; all[i] == wanted; });
        if (hit) return i;
    }
    return -1;
}

static int jump(int n) {
    int r = ({ int k = n; if (k > 3) goto big; k * 2; });
    return r;
big:
    return 100 + n;
}

static int retry(int n) {
    return ({ int tries = 0; again: tries++; if (tries < n) goto again; tries; });
}

int main(void) {
    int once = MAX(next(), 0);
    printf("%d %d\n", once, calls);
    printf("%d %.2f %ld\n", MAX(3, 2 + 5), MAX(1.5, 2), MAX(3L, -4));
    printf("%d\n", MAX(MAX(1, 9), MAX(4, MAX(2, 7))));
    int a = 1, b = 2;
    SWAP(a, b);
    printf("%d %d\n", a, b);

    struct Item item = { 42, { NULL } };
    struct Link *link = &item.link;
    printf("%d\n", container_of(link, struct Item, link)->value);

    struct Point p = ({ struct Point q = { a, b }; q.x += 10; q; });
    printf("%d %d %d\n", p.x, p.y, ({ struct Point q = p; q.y++; q; }).y);
    printf("%s\n", ({ const char *s = "text"; s + 1; }));
    printf("%d\n", sum(({ int i = 0; while (i < 5) i++; i; }), ({ int i = 7; i--; i; })));

    int list[4] = { 5, -1, 8, 200 };
    printf("%d %d %d\n", find(list, 4, 8), find(list, 4, 200), first(list));
    printf("%d %d %d\n", first(NULL), jump(2), jump(9));
    printf("%d\n", retry(4));
    printf("%d\n", ({ int k = a; if (k > 1) goto done; k = 50; done: k; }));

    ({ calls = 5; });                  // No value is used
    ({ if (a) calls++; });             // Nor is there one
    ({ });
    __extension__ ({ calls++; });
    printf("%d\n", calls);
    if (({ int c = calls; c > 6; }) && ({ calls = 0; 1; })) printf("both %d\n", calls);
    for (int i = ({ int k = 1; k; }); ({ i < 4; }); ({ i++; })) printf("%d ", i);
    printf("\n");
    int n = 1 ? ({ a = 7; a; }) : ({ a = 8; a; });
    printf("%d %d\n", n, a);
    printf("%zu %zu %d\n", sizeof ({ char c = 1; c; }), sizeof(({ next(); 1L; })), calls);
    char *text = ({ char *s = malloc(8); if (!s) exit(1); strcpy(s, "owned"); s; });
    printf("%s\n", text);
    printf("%d\n", ({ int arr[3] = { 1, 2, 3 }; arr[1] + ({ int in = arr[2]; in * 10; }); }));
    printf("%d\n", ({ static int kept = 3; kept++; kept; }));
    free(text);
    return 0;
}
