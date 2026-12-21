// expect-exit: 42
// A variable is set once its address was given to someone who can write to it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set(int *out) { *out = 5; }
static int parse(const char *s, int *out) { return sscanf(s, "%d", out) == 1; }
static char *make(void) { char *p = malloc(2); if (p) strcpy(p, "m"); return p; }
static int make_into(char **out) { *out = make(); return *out != NULL; }
static void swap(int *a, int *b) { int t = *a; *a = *b; *b = t; }

int main(int argc, char **argv) {
    int x;
    set(&x);                                        // 5
    int a, b;
    if (sscanf("7 8", "%d %d", &a, &b) != 2) return 1;
    swap(&a, &b);                                   // 8, 7
    int n;
    if (!parse("10", &n)) return 1;                 // 10
    int y, *p = &y;
    *p = 4;                                         // 4
    int copied, from = 6;
    memcpy(&copied, &from, sizeof copied);          // 6
    int branch;
    if (argc > 100) branch = 1; else set(&branch);
    branch -= 4;                                    // 1
    char *text;
    if (!make_into(&text)) return 1;
    int ok = text[0] == 'm';                        // 1
    free(text);
    int total = 0;
    for (int i = 0; i < 2; i++) { int r; if (parse("0", &r)) total += r; }
    double d;
    if (sscanf("0.5", "%lf", &d) != 1) return 1;
    return x + a + b + n + y + copied + branch + ok + total + (int)(d * 2) - 1;
}
