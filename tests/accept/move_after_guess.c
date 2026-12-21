// expect-exit: 42
// `index` and `strfry` stand in for functions in other files: the result might point into
// the argument of the first call, and the second might free it, but both are only guesses.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *index(const char *s, int c);
char *strfry(char *s);

static int after(char *path) {
    char *base = index(path, '/');      // Not a function that the compiler knows
    char *mixed = strfry(path);
    return (mixed != NULL) + (base ? base[0] != 0 : 0) + (path[0] != 0);
}
static int in_a_loop(char *path) {
    int t = 0;
    char *last = NULL;
    for (int i = 0; i < 3; i++) {
        strfry(path);
        last = index(path, 0);
        t += last != NULL;
    }
    return t;
}
int main(void) {
    char path[8] = "a/b/c";
    return after(path) + in_a_loop(path) + 36;
}
