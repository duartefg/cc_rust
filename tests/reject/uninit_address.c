// expect-error: use of possibly-uninitialized variable `plain`
// expect-error: use of possibly-uninitialized variable `shown`
// expect-error: use of variable `half` which is uninitialized on some control-flow paths
// expect-error: use of possibly-uninitialized variable `early`
// Only an address that can be written through sets a variable, and only from there on.
#include <stdio.h>
static void show(const int *p) { printf("%p\n", (const void *)p); }
static void set(int *p) { *p = 1; }

int main(int argc, char **argv) {
    int plain;
    int shown;
    show(&shown);
    int half;
    if (argc > 1) set(&half);
    int early;
    int before = early;
    set(&early);
    return plain + shown + half;
}
