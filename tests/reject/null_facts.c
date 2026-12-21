// expect-error: dereference of `a`, which may be null
// expect-error: dereference of `b`, which may be null
// expect-error: dereference of null pointer `tail1`
// expect-error: dereference of `tail2`, which may be null
// expect-error: dereference of `tail3`, which may be null
// expect-error: dereference of `tail4`, which may be null
// expect-error: call through `cleared.open`, which may be null
// expect-error: call through `copied.open`, which may be null
// expect-error: call through `escaped.open`, which may be null
// expect-error: call through `unset.close`, which may be null
// expect-error: `comes_back` is declared `noreturn`, but it may return
// What is known about a pointer ends when something may have changed it.
#include <stdlib.h>
#include <stdnoreturn.h>
struct Node { int v; struct Node *next; };
struct Ops { void (*open)(void); void (*close)(void); };
struct Node *get(void);
static void nop(void) {}

int set_again(int *a, int c) { if (!a) return 0; if (c) a = NULL; if (a != NULL && c) return 1; return *a; }
static void maybe_exit(int c) { if (c) exit(1); }
int not_noreturn(int n) { int *b = malloc(4); if (!b) maybe_exit(n); *b = 1; n = *b; free(b); return n; }

void only_head(struct Node *n) {
    struct Node *head1 = NULL, *tail1 = NULL;
    for (int i = 0; i < 3; i++) { if (!head1) head1 = n; else tail1->next = n; }
}
void tail_reset(struct Node *n) {
    struct Node *head2 = NULL, *tail2 = NULL;
    for (int i = 0; i < 3; i++) { if (!head2) head2 = tail2 = n; else { tail2->next = n; tail2 = NULL; } }
}
void wrong_way(struct Node *n, int c) {
    struct Node *head3 = NULL, *tail3 = NULL;
    if (c) { head3 = n; } else { head3 = tail3 = n; }
    if (head3) tail3->next = n;
}
void through_address(struct Node *n, void (*f)(struct Node **)) {
    struct Node *head4 = NULL, *tail4 = NULL;
    for (int i = 0; i < 3; i++) { if (!head4) head4 = tail4 = n; else { tail4->next = n; tail4 = i ? NULL : n; } }
    f(&head4);
}

static struct Ops cleared = { nop, nop }, copied = { nop, nop }, escaped = { nop, nop }, unset = { nop };
void clear(void) { cleared.open = NULL; }
void copy(struct Ops o) { copied = o; }
struct Ops *escape(void) { return &escaped; }
void g1(void) { cleared.open(); }
void g2(void) { copied.open(); }
void g3(void) { escaped.open(); }
void g4(void) { unset.close(); }
noreturn void comes_back(int c) { if (c) exit(1); }
int main(void) { return 0; }
