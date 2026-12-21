// expect-exit: 42
// Borrows that end earlier, or cover less, than a function call or a pointer suggests
#include <stdlib.h>
#include <string.h>
struct Node { int v; struct Node *next; };
struct State { int depth; struct Node *list, *other; struct { int id; } hooks; const char *src; };

// The result comes from `s`, not from `st`
static const char *skip(struct State *st, const char *s) { st->depth++; return *s == ' ' ? skip(st, s + 1) : s; }
static struct Node *make(int *id) { struct Node *n = malloc(sizeof(struct Node)); if (!n) exit(1); n->v = (*id)++; n->next = NULL; return n; }
static const char *name_of(int i, int *pos) { static const char *const names[] = { "a", "b" }; *pos = i; return names[i]; }
static int length(char *s) { return (int)strlen(s); }
static int sum(char *s, int n) { int t = 0; while (n-- > 0) t += s[n] - '0'; return t; }
static int run(struct State *st, int depth) { return st->depth + depth; }

static int members(struct State *st) {
    int *id = &st->hooks.id;
    st->depth = 3;                     // Another member of `*st`
    struct Node **p = &st->list, *n = st->other;
    *id += st->depth;
    return *id + (*p == n);
}
static void unlink_odd(struct Node **p) {
    struct Node *curr;
    while ((curr = *p) != NULL) {
        if (curr->v & 1) { *p = curr->next; curr->next = NULL; free(curr); }
        else p = &curr->next;          // `curr` moves on, `p` stays where it is
    }
}
static const char *position(void) { int pos; const char *name = name_of(1, &pos); return pos ? name : "?"; }

int main(void) {
    struct State st = { 0, NULL, NULL, { 5 }, "  x" };
    const char *s = skip(&st, st.src);
    st.depth += 10;                                 // `s` does not point into `st`
    int t = skip(&st, s)[0] == 'x' ? st.depth : 0;  // 14
    t += members(&st);                              // 8
    int id = 1;
    struct Node *a = make(&id);
    id = 2;
    struct Node *b = make(&id);
    b->next = NULL;
    a->next = b;
    struct Node *list = a;
    unlink_odd(&list);
    t += list ? list->v : 0;                        // 2
    free(list);
    char digits[4] = "123";
    t += sum(digits, length(digits));               // 6
    t += run(&st, st.depth);                        // 6
    return t + position()[0] - 'b' + 5;
}
