// expect-error: use of variable `y` which is uninitialized on some control-flow paths
// Jumping to a `case` inside a block skips the initializations before it
int skipped(int x) {
    switch (x) {
    case 1: {
        int y = 5;
    case 2:
        return y;
    }
    }
    return 0;
}
int main(void) { return skipped(1) == 5 ? 0 : 1; }
