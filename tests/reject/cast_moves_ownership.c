// expect-error: use of moved pointer `p`
// expect-note: value moved here
// A pointer cast is a copy of an owned pointer, so ownership moves to `bytes`.
void *malloc(int size);
int main() {
    int *p = malloc(4);
    if (!p) return 1;
    char *bytes = (char *)p;
    bytes[0] = 1;
    return *p;
}
