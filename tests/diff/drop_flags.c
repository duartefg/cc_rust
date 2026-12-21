// Pointers that own an allocation on some paths only are freed exactly once, also after
// being copied to another owner (glibc aborts on a double free)
#include <stdio.h>
#include <stdlib.h>

struct Box { int *p; int n; };

int peek(const int *p) { return p ? *p : -1; }


int conditional(int n) {
    int *a = malloc(sizeof(int));
    if (!a) return 0;
    *a = n;
    int *d = n > 1 ? a : 0;
    return peek(d);
}

int copied(int n) {
    int *a = malloc(sizeof(int));
    if (!a) return 0;
    *a = n;
    int *d = 0;
    if (n > 1) d = a;
    int *e = d;
    int *f = e;
    return peek(f);
}

int in_struct(int n) {
    int *a = malloc(sizeof(int));
    if (!a) return 0;
    *a = n;
    struct Box x;
    x.n = 1;
    x.p = 0;
    if (n > 1) x.p = a;
    struct Box y = x;
    return peek(y.p) + y.n;
}

int looped(int n) {
    int total = 0;
    for (int i = 0; i < n; i += 1) {
        int *a = malloc(sizeof(int));
        if (!a) return 0;
        *a = i;
        int *d = i % 2 == 0 ? a : 0;
        int *e = d;
        total += peek(e);
    }
    return total;
}

int main(void) {
    for (int n = 0; n < 4; n += 1) {
        printf("%d %d %d %d\n", conditional(n), copied(n), in_struct(n), looped(n));
    }
    return 0;
}
