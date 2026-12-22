// expect-error: dereference of `current`, which may be null
// expect-note: global pointer `current` is null until it is set, and any function may reset it
// An alias of a global variable is the same variable to the safety checks: a null pointer
// stored through it is in the target
#include <stddef.h>

int *current;
extern int *current_alias __attribute__((alias("current")));
int value = 1;

int main(void) {
    current = &value;
    current_alias = NULL;
    return *current;
}
