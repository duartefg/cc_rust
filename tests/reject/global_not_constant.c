// expect-error: the initializer of global `twice` is not a constant
// Globals are initialized before main() runs: only compile-time constants are allowed.
int base = 21;
int twice = base * 2;

int main() {
    return twice;
}
