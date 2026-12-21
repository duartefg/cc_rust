// expect-error: use of moved pointer `s.data`
#include <stdlib.h>

struct S { int n; struct { int *data; }; };

int main(void) {
    struct S s;
    s.n = 0;
    s.data = malloc(sizeof(int));
    int *taken = s.data;
    free(taken);
    free(s.data);
    return 0;
}
