// expect-exit: 42
// Memory owned by a variable of `({ ... })` is freed once, after the value was read
#include <stdlib.h>
#define FIRST(p) ({ __typeof__(p) p_ = (p); p_[0]; })
#define MAKE(n) ({ int *new_ = malloc(sizeof(int)); if (!new_) return 1; *new_ = (n); new_; })
struct Box { int *data; };
static int early(int c) {
    int *kept = MAKE(5);
    int n = ({ int *local = MAKE(6); if (c) return *local + *kept; *local; });
    return n;
}
static int leave(int c) {
    int total = 0;
    for (int i = 0; i < 4; i++) {
        total += ({ int *p = MAKE(i); if (i == c) continue; *p; });
    }
    return total;
}
int main(void) {
    int *a = MAKE(10);
    int n = FIRST(a);                           // `a` is given to the block
    struct Box box = ({ struct Box b = { MAKE(3) }; b; });
    n += *box.data;                             // 13
    free(box.data);
    int *b = n ? ({ int *t = MAKE(4); t; }) : NULL;
    if (b) n += *b;                             // 17
    return n + early(0) + early(1) + leave(1) + 3;   // 17 + 6 + 11 + 5 + 3
}
