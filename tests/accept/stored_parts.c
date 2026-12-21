// expect-exit: 42
// A pointer computed from an owned one keeps the memory alive when it is stored: the owner
// gives it up, and nothing is freed too early.
#include <stdlib.h>
#include <string.h>

struct Span { char *from; const char *to; };
static char *part;
static const char *label;
static struct Span span;
static int total;

static char *text(const char *s) {
    char *copy = malloc(strlen(s) + 1);
    if (!copy) exit(1);
    return strcpy(copy, s);
}
static void set_label(const char *s) { label = s; }
static void set_part(char *s) { part = s; }

static void in_global(void) { char *p = malloc(4); if (!p) exit(1); strcpy(p, "abc"); part = p + 1; }
static void in_const(void) { char *p = malloc(4); if (!p) exit(1); strcpy(p, "de"); const char *k = p; label = k; }
static void by_call(void) {
    char *p = malloc(4), *q = malloc(4);
    if (!p || !q) exit(1);
    strcpy(p, "fg"); strcpy(q, "hij");
    set_label(p);
    set_part(q + 2);
}
static void in_struct(void) {
    char *p = malloc(8);
    if (!p) exit(1);
    strcpy(p, "klmnop");
    struct Span s = { p + 1, p + 3 };
    span = s;
}
static void either(int c) {
    char *p = malloc(4), *q = malloc(4);
    if (!p || !q) exit(1);
    strcpy(p, "p"); strcpy(q, "q");
    char *x = c ? p + 0 : q + 0;
    part = x;
}
static void after_move(void) {
    char *p = malloc(4);
    if (!p) exit(1);
    strcpy(p, "rst");
    char *last = p + 2;
    char *q = p;                       // `q` owns it now, and gives it up below
    part = last;
}
static int local_use(void) {
    char *p = malloc(4);               // Still freed here: `end` stays local
    if (!p) exit(1);
    strcpy(p, "uvw");
    char *end = p;
    while (*end) end++;
    char *copy = strdup(end - 1);
    int c = copy ? copy[0] : 0;
    free(copy);
    return c;
}
static char *copied(void) {
    char *p = malloc(4);
    if (!p) exit(1);
    strcpy(p, "xy");
    return strdup(p);                  // New memory: `p` is freed here
}
static void set(char **out) { *out = text("z"); }

static void expect(const char *s, char c) { if (s) total += s[0] == c; }

int main(void) {
    in_global(); expect(part, 'b');
    in_const(); expect(label, 'd');
    by_call(); expect(label, 'f'); expect(part, 'j');
    in_struct(); expect(span.from, 'l'); expect(span.to, 'n');
    either(1); expect(part, 'p');
    either(0); expect(part, 'q');
    after_move(); expect(part, 't');
    total += local_use() == 'w';
    char *c = copied();
    expect(c, 'x');
    free(c);
    c = NULL;
    set(&c);                           // Its address can be taken again
    expect(c, 'z');
    return total + 30;
}
