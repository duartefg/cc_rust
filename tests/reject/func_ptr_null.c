// expect-error: call through null function pointer `f`
// expect-error: call through `g`, which may be null
// expect-error: call through `global`, which may be null
// expect-error: call through null function pointer `s.done`
// expect-note: `g` is null on some paths that reach the call
// Calling a null function pointer crashes, so it is checked like a dereference
#include <stddef.h>

int one(void) { return 1; }
int (*global)(void) = one;
struct Job { int (*done)(void); };

int main(int argc, char **argv) {
    int (*f)(void) = 0;
    int (*g)(void) = NULL;
    struct Job s;
    if (argc > 1) g = one;
    s.done = NULL;
    return f() + g() + global() + s.done();
}
