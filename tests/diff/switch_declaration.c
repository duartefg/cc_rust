// Declarations before the first label of a `switch`, as SQLite's generated parser has: the
// names are in scope in every arm, and nothing before the first label runs
#include <stdio.h>

typedef union { int i; double d; const char *s; } Minor;

static const char *reduce(int rule, Minor *in) {
    static char buf[48];
    switch (rule) {
        Minor result;
        static int calls;
        int a, b;
        struct pair { int x, y; };
    case 0:
        result.i = in->i * 2;
        snprintf(buf, sizeof buf, "int %d (%d)", result.i, ++calls);
        break;
    case 1:
        result.d = in->d / 4;
        snprintf(buf, sizeof buf, "double %.2f (%d)", result.d, ++calls);
        break;
    case 2: {
        struct pair p = { 3, 4 };
        a = p.x;
        b = p.y;
        snprintf(buf, sizeof buf, "pair %d (%d)", a * b, ++calls);
        break;
    }
    default:
        result.s = "other";
        snprintf(buf, sizeof buf, "%s (%d)", result.s, ++calls);
    }
    return buf;
}

int main(void) {
    Minor m;
    m.i = 21;
    printf("%s\n", reduce(0, &m));
    m.d = 3.0;
    printf("%s\n", reduce(1, &m));
    printf("%s\n", reduce(2, &m));
    printf("%s\n", reduce(7, &m));
    return 0;
}
