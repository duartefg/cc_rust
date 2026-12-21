// expect-error: use of dangling pointer `part`: `w` is no longer in scope
// expect-error: use of moved pointer `p`
// A pointer that is null on one path and owns memory on another owns it afterwards.
#include <stdlib.h>
static char *kept;
void keep(char *p) { kept = p; }
char first(int c) {
    char *part = "x";
    {
        char *w = NULL;
        if (c) {
            w = malloc(16);
            if (!w) return 0;
            w[0] = w[1] = 'b';
            part = w + 1;
        }
        if (w) w[0] = 'c';
    }
    return part[0];
}
char second(int c) {
    char *p = NULL;
    if (c) p = malloc(4);
    if (!p) return 0;
    keep(p);
    return p[0];
}
int main(void) { return 0; }
