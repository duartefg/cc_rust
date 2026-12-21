// expect-error: cannot return reference to local variable `copied` (dangling stack pointer)
// expect-error: cannot return reference to local variable `found` (dangling stack pointer)
// expect-error: cannot return reference to local variable `line` (dangling stack pointer)
// expect-error: cannot return reference to local variable `spaced` (dangling stack pointer)
// expect-error: cannot return reference to local variable `second` (dangling stack pointer)
// expect-error: cannot return reference to local variable `circle` (dangling stack pointer)
// expect-error: cannot return reference to local variable `label` (dangling stack pointer)
// expect-error: cannot return reference to local variable `joined` (dangling stack pointer)
// expect-error: use of dangling pointer `p`: `block` is no longer in scope
// expect-error: dangling pointer: cannot store address of stack variable `given` into outliving pointer `out`
// Functions that return one of their arguments, or a pointer computed from it, also ones
// defined later, return a pointer into the caller's array.
#include <stdio.h>
#include <string.h>

struct Label { int n; char text[8]; };
static char *text_of(struct Label *l) { return l->text; }
static char *skip(char *s) { while (*s == ' ') s++; return s; }
static const char *either(const char *a, const char *b) { return *a ? a : b; }
char *ping(char *s, int n);
char *pong(char *s, int n) { return n ? ping(s, n - 1) : s; }
char *ping(char *s, int n) { return pong(s + 1, n); }
static char *later(char *s);

char *copy(void) { char copied[8]; return strcpy(copied, "x"); }
char *find(void) { char found[8] = "a=b"; return strchr(found, '='); }
char *read_line(FILE *f) { char line[80]; return fgets(line, sizeof line, f); }
char *trim(void) { char spaced[8] = "  x"; char *s = skip(spaced); return s + 1; }
const char *choose(const char *s) { char second[8] = "x"; return either(s, second); }
char *around(void) { char circle[8] = "xyz"; return ping(circle, 2); }
char *in_struct(void) { struct Label label = { 1, "x" }; return skip(label.text); }
char *nested(void) { char joined[8] = "x"; return later(strcat(joined, "y")); }
void give(char **out) { char given[8] = "x"; *out = skip(given); }
static char *later(char *s) { return (char *)memset(s, 0, 1); }

int main(void) {
    char *p;
    { char block[8] = " x"; p = skip(block); }
    struct Label l = { 1, "x" };
    return *p + *text_of(&l);
}
