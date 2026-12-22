// expect-error: `case` label not inside a `switch`
// expect-error: `default` label not inside a `switch`
int outside(int x) {
    if (x) {
    case 4:
        return 1;
    }
    while (x--) {
    default: ;
    }
    return 0;
}
int main(void) { return outside(0); }
