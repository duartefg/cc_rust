// expect-error: cannot return reference to local variable `text` (dangling stack pointer)
// expect-error: cannot return reference to local variable `s` (dangling stack pointer)
// An array becomes a pointer to its first element, which is gone after the return.
struct Label { int n; char text[8]; };

char *from_array(void) {
    char text[8];
    text[0] = 0;
    return text;
}

char *from_member(void) {
    struct Label s;
    s.text[0] = 0;
    return s.text;
}

int main(void) {
    return from_array() == from_member();
}
