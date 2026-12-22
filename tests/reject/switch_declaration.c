// expect-error: this never runs: the `switch` jumps past it to a `case` or `default`
// expect-error: this never runs: the `switch` jumps past it to a `case` or `default`
// Before the first label of a `switch`, only declarations that set nothing: a statement
// there, or a local's initial value, would never run
#include <stdio.h>

int counted(int n) {
    switch (n) {
        int total = 10;
    case 1:
        return total;
    }
    return 0;
}

int printed(int n) {
    switch (n) {
        puts("checking");
    case 1:
        return 1;
    default:
        return 0;
    }
}

int main(void) {
    return counted(1) + printed(1);
}
