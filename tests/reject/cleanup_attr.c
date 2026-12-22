// expect-error: `__attribute__((cleanup))` is not supported
// `cleanup(f)` calls `f` when the variable goes out of scope: refused, since ignoring it
// would leave what `f` does undone
#include <stdlib.h>
static void release(char **p) { free(*p); }
int main(void) {
    __attribute__((cleanup(release))) char *buf = malloc(8);
    return buf == NULL;
}
