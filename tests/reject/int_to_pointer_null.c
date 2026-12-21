// expect-error: dereference of null pointer `zero`
// expect-error: cannot free `t`: it borrows from `p`, which owns the memory
// A constant zero cast to a pointer is null, also when it is computed. Other checks go on
// as before in a file that casts integers to pointers.
#include <stdlib.h>
int main(int argc, char **argv) {
    int *zero = (int *)(4 - 4);
    char *p = malloc(4);
    if (!p) return 1;
    p[0] = *(char *)(long)argv;
    const char *t = p;
    free((char *)t);
    return *zero;
}
