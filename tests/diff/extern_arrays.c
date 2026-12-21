// `extern T x[];` declares an array whose length is given later, or in another file.
#include <stdio.h>

extern int table[];
extern const char *const names[];
extern const char banner[];
extern int table[];                    // Any number of times
extern struct Point { int x, y; } points[];
extern char grid[][3];

int first(void) { return table[0] + table[3]; }
const char *name(int i) { return names[i]; }
int *slot(int i) { return &table[i]; }
long gap(void) { return &table[4] - table; }
int *const after_two = table + 2;      // An address constant without the length

int table[4] = { 10, 20, 30, 40 };
extern int table[];                    // Keeps the length
extern int table[4];
const char *const names[] = { "zero", "one", "two" };
const char banner[] = "hello";
struct Point points[2] = { { 1, 2 }, { .y = 4 } };
char grid[2][3] = { "ab", "cd" };
extern int sized[5];
extern int sized[];
int sized[5];

int main(void) {
    printf("%d %s %s\n", first(), name(1), banner);
    *slot(1) += 5;
    printf("%d %ld %d\n", table[1], gap(), *after_two);
    printf("%zu %zu %zu %zu\n", sizeof table, sizeof names / sizeof *names, sizeof banner, sizeof sized);
    printf("%d %d %s\n", points[1].x, points[1].y, grid[1]);
    return 0;
}
