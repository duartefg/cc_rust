// expect-exit: 42
// Structs that hold pointers computed from an owned one, passed by value: the memory lives
// as long as someone may still have such a pointer, and is freed here otherwise.
#include <stdlib.h>
#include <string.h>

struct Span { char *from; char *to; };
struct Doc { int id; struct Span body; };
static struct Span kept;
static struct Doc last;
static char *names[4];
static int count, total;

static char *text(const char *s) { char *p = malloc(8); if (!p) exit(1); return strcpy(p, s); }
static int length(struct Span s) { return (int)(s.to - s.from); }
static void keep(struct Span s) { kept = s; }
static void keep_later(struct Span s, int n) { if (n) keep_later(s, n - 1); else keep(s); }
static void keep_nested(struct Doc d) { struct Span s = d.body; kept.from = s.from; }
static struct Span same(struct Span s) { return s; }
static char *start(struct Span s) { return s.from; }
static void add(char *name) { names[count++] = name; }
static void reset(struct Span *s) { s->from = NULL; s->to = NULL; }

static void by_value(void) {
    char *p = text("abcdef");
    struct Span s = { p + 1, p + 3 };
    keep(s);
}
static void indirectly(void) {
    char *p = text("ghijkl");
    struct Span s = { p + 2, p + 5 };
    keep_later(s, 2);
}
static void nested(void) {
    char *p = text("mnopqr");
    struct Doc d = { 1, { p + 3, NULL } };
    keep_nested(d);
}
static void through_result(void) {
    char *p = text("stuvwx");
    struct Span s = { p + 4, p + 5 };
    kept = same(s);
}
static int only_used(void) {
    char *p = text("12345");
    struct Span s = { p + 1, p + 4 };
    int n = length(s);
    char *first = start(s);
    n += first[0] == '2';
    return n + (p[0] == '1');           // `p` is still ours, and freed here
}
static void given_away(void) {
    struct Span s = { text("yz"), NULL };
    add(s.from);
    reset(&s);                          // Whoever has it now, it is not freed here
    s.from = text("again");
    struct Span moved = s;
    s.from = NULL;                      // Set again, so `&s` is fine
    reset(&s);
    total += moved.from ? moved.from[0] == 'a' : 0;
}

static int is(const char *s, char c) { return s && *s == c; }

int main(void) {
    by_value(); total += is(kept.from, 'b') && is(kept.to, 'd');
    indirectly(); total += is(kept.from, 'i') && is(kept.to, 'l');
    nested(); total += is(kept.from, 'p');
    through_result(); total += is(kept.from, 'w') && length(kept) == 1;
    total += only_used();                               // 5
    given_away(); total += names[0] && names[0][1] == 'z';
    last.id = 31;
    return total + last.id;
}
