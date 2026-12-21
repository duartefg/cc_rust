// expect-exit: 42
// Addresses of locals in globals that are set again in time, and results of functions
// that do not point into their arguments.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Context { int depth; struct Context *up; const char *name; };
static struct Context *current;
static struct Context root;
static const char *names[3];
static int total;

static void visit(void) { struct Context *c = current; if (c) total += c->depth; }

static void nested(int depth) {
    struct Context here = { depth, current, "here" };
    struct Context *saved = current;
    current = &here;
    visit();
    if (depth < 3) nested(depth + 1);
    current = saved;                    // Before `here` is gone
}
static int leaves_early(int c) {
    int value = 1;
    struct Context mine = { value, NULL, NULL };
    current = &mine;
    if (c) { current = NULL; return 1; }
    visit();
    current = NULL;
    return 0;
}
static void fails(int c) {
    struct Context last = { 1, NULL, NULL };
    current = &last;
    if (c) exit(1);                     // Never returns
    current = &root;
}
static void fill(void) {
    char text[8] = "abc";
    names[1] = text;
    root.name = text;
    total += names[1] == text;
    names[1] = NULL;
    struct Context empty = { 0, NULL, NULL };
    root = empty;                       // Sets `root.name` as well
}
static char *duplicate(const char *s) {
    char *copy = malloc(strlen(s) + 1);
    if (!copy) return NULL;
    for (int i = 0; i == 0 || s[i - 1]; i++) copy[i] = s[i];
    return copy;
}
static char *make(void) { char text[8] = "heap"; return duplicate(text); }
static char *libc_copy(void) { char text[8] = "heap"; return strdup(text); }
static const char *lookup(const char *key) {
    static const char *known[2] = { "red", "blue" };
    for (int i = 0; i < 2; i++) if (strcmp(known[i], key) == 0) return known[i];
    return "none";
}
static const char *search(void) { char key[8] = "blue"; return lookup(key); }
static char *renew(char *s) { s = duplicate(s); return s; }     // No longer the parameter
static char *renewed(void) { char text[8] = "new"; return renew(text); }
static const char *use_first(const char *a, const char *b) { return b[0] ? a : "empty"; }
static const char *kept(const char *s) { char tmp[4] = "t"; return use_first(s, tmp); }

int main(int argc, char **argv) {
    struct Context top = { 4, NULL, "top" };
    current = &top;                     // Lives as long as the program
    visit();
    nested(1);
    current = NULL;
    total += leaves_early(0) + leaves_early(1);
    fails(argc > 5);
    fill();
    char *a = make(), *b = libc_copy(), *c = renewed();
    if (!a || !b || !c) return 1;
    total += (int)(strlen(a) + strlen(b) + strlen(c));
    free(a); free(b); free(c);
    total += (int)strlen(search()) + (int)strlen(kept("0123456789")) + 4;
    current = &top;
    return total;
}
