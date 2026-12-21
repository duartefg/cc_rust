// expect-exit: 42
// A pointer whose scope is entered again owns nothing at first, so it is not freed twice.
#include <stdlib.h>

struct Box { int *value; int size; };

static int in_switch(int c) {
    int t = 0;
    switch (c) {
        case 1:;
            char *p = malloc(4);
            if (p) { p[0] = 5; t = p[0]; }
            break;
        case 2:;
            struct Box b = { malloc(sizeof(int)), 1 };
            if (b.value) { *b.value = 6; t = *b.value; }
            break;
        default:
            t = 1;
    }
    return t;
}

int main(void) {
    int total = 0;
    for (int i = 0; i < 4; i++) {
        char *p;                              // Set on some passes only
        if (i % 2 == 0) {
            p = malloc(4);
            if (p) { p[0] = 7; total += p[0]; }
        }
        struct Box box;
        if (i == 1) box.value = malloc(sizeof(int));
        if (i == 3) continue;
        total += 1;
    }                                         // 14 + 3
    for (int i = 0; i < 4; i++) total += in_switch(i);   // 1 + 5 + 6 + 1
    int n = 0;
    while (n < 3) {
        int *q;
        if (n++ == 1) continue;
        q = malloc(sizeof(int));
        if (!q) break;
        *q = 6;
        total += *q;
    }                                         // 12
    return total;
}
