// expect-error: mismatched types in variable initializer: expected `int (*)(int, int)`, found `int (*)(int)`
// expect-error: mismatched types in variable initializer: expected `void (*)(const int*)`, found `void (*)(int*)`
// expect-error: mismatched types in variable initializer: expected `int*`, found `int (*)(int)`
// expect-error: mismatched types in variable initializer: expected `int (*)(int)`, found `void*`
// expect-error: mismatched types in variable initializer: expected `void (*)(const int*)`, found `void*`
// expect-error: this function takes 1 argument(s) but 2 argument(s) were supplied
// expect-error: cannot call a value of type `int`
// expect-error: cannot assign to non-lvalue expression
// expect-error: `int (int)` is a function type, which has no values
// expect-error: cannot take the size of `int (int)`
// expect-error: cannot cast `double` to `int (*)(int)`
// The type of a function pointer must match, down to the `const` that decides who owns an argument.
// A function pointer may become a `void *`, but going back takes a cast.
#include <stdlib.h>

int one(int x) { return x; }
void take(int *p) { free(p); }

int main(int argc, char **argv) {
    int (*two)(int, int) = one;
    void (*lend)(const int *) = take;
    int *data = one;
    int (*code)(int) = malloc(16);
    void *erased = take;
    void (*borrows)(const int *) = erased;
    int (*f)(int) = one;
    f(1, 2);
    argc(1);
    one = one;
    f++;
    int size = sizeof(one);
    f = (int (*)(int))1.5;
    return 0;
}
