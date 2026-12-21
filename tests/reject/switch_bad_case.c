// expect-error: duplicate `case` value 1
// expect-error: the `case` value must be a constant
// expect-error: multiple `default` labels in one `switch`
enum { ZERO, ONE };

int main(void) {
    int n = 1;
    switch (n) {
        case ONE: return 1;
        case 1: return 2;
        case n: return 3;
        default: return 4;
        default: return 5;
    }
}
