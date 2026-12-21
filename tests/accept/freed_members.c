// expect-exit: 42
// Memory behind members of a struct that belongs to the caller: freed, and set again before it is used
#include <stdlib.h>
#include <string.h>
struct T { char *data; int n, cap; struct T *next; };
static void clear(struct T *t) { free(t->data); t->data = NULL; t->n = 0; }
static void half(struct T *t) { free(t->data); }
static void grow(struct T *t) { if (t->n == t->cap) { t->cap = t->cap * 2 + 8; t->data = realloc(t->data, t->cap); if (!t->data) exit(1); } }
static void twice(struct T *t) { clear(t); clear(t); }
static void tidy(struct T *t) { free(t->data); t->data = NULL; if (t->data) exit(2); }
static void wipe(struct T *t) { free(t->data); memset(t, 0, sizeof(*t)); }
static void via(struct T *t) { free(t->data); char **q = &t->data; *q = NULL; if (t->data) t->data[0] = 1; free(t->data); }
static void maybe(struct T *t, int c) { if (c) free(t->data); else t->n++; if (!c) t->data[0] = 'm'; else t->data = NULL; }
static void all(struct T *t) { while (t) { struct T *next = t->next; free(t->data); free(t); t = next; } }
static void reuse(struct T *t) { half(t); t->data = strdup("new"); if (t->data) t->data[0] = 'N'; }
static int again(struct T *t) { char *p = t->data; int c = p ? p[0] : 0; clear(t); p = t->data; return c + (p == NULL); }
static void other(struct T *a, struct T *b) { char *p = b->data; clear(a); if (p) p[0] = 'z'; }
static int peek(struct T *t, int c) { return c && t->data ? t->data[0] : 0; }        // Not on every path
static int unused(struct T *t) { half(t); int n = peek(t, 0); t->data = NULL; return n; }
static void refill(struct T *t) { t->data = calloc(1, 4); }
static void renewed(struct T *t) { half(t); refill(t); half(t); t->data = NULL; }
static void maybe_same(struct T *t, struct T *u) { half(t); refill(u); half(t); t->data = NULL; }
int main(void) {
    struct T *a = calloc(1, sizeof(*a)), *b = calloc(1, sizeof(*b));
    if (!a || !b) return 1;
    grow(a); a->data[0] = 'a'; grow(b); b->data[0] = 'b';
    other(a, b); twice(a); tidy(a); wipe(a); via(a);
    if (b->data[0] != 'z') return 2;
    reuse(a); if (!a->data || a->data[0] != 'N') return 3;
    int r = again(a); if (r != 'N' + 1) return 4;
    if (unused(a)) return 5;
    renewed(a); maybe_same(a, a);
    maybe(b, 1); wipe(b);
    a->next = b; all(a);
    return 42;
}
