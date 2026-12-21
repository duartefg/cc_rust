// expect-error: the initializer of global `g` is not a constant
// LONG_MIN / -1 does not fit in `long`
long g = (-9223372036854775807L - 1) / -1;

int main() {
    return 0;
}
