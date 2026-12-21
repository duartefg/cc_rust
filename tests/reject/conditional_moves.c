// expect-error: use of pointer `p` which may have been moved on another branch
#include <stdlib.h>

int main(int argc, char **argv) {
    int *p = malloc(sizeof(int));
    int *q = argc > 1 ? p : 0;
    free(q);
    free(p);
    return 0;
}
