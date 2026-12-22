// expect-error: duplicate `case` value 1
// expect-error: multiple `default` labels in one `switch`
// A `case` or `default` inside a statement counts with the others of its `switch`
int dup(int x) {
    switch (x) {
    case 1:
        if (x) {
    case 1:
            return 2;
        }
    default:
        { default: return 3; }
    }
    return 0;
}
int main(void) { return dup(1); }
