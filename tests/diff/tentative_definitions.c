// Tentative definitions: a global declared without a value, as SQLite's amalgamation does
// before defining it, is defined by the declaration with a value, before or after it, and
// is zero if none has one
#include <stdio.h>

static unsigned trace;
unsigned trace_mask(void) { return trace; }
static unsigned trace = 0x40;

int counter;
int counter;
int counter = 7;
int counter;

const char *directory;
const char *directory;

static int table[4];
static int table[4] = { 1, 2, 3, 4 };

struct point { int x, y; };
struct point origin;
struct point origin = { 5, 6 };

double ratio = 1.5;
double ratio;

int untouched;
int untouched;

int main(void) {
    printf("%x %d %s %d %d %d %.1f %d\n", trace_mask(), counter, directory ? directory : "(null)",
           table[0] + table[3], origin.x, origin.y, ratio, untouched);
    counter++;
    printf("%d\n", counter);
    return 0;
}
