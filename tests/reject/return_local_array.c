// expect-error: cannot return reference to local variable `text` (dangling stack pointer)
// expect-error: cannot return reference to local variable `s` (dangling stack pointer)
// expect-error: cannot return reference to local variable `cast` (dangling stack pointer)
// expect-error: cannot return reference to local variable `moved` (dangling stack pointer)
// expect-error: cannot return reference to local variable `element` (dangling stack pointer)
// expect-error: cannot return reference to local variable `aliased` (dangling stack pointer)
// expect-error: cannot return reference to local variable `grid` (dangling stack pointer)
// expect-error: cannot return reference to local variable `maybe` (dangling stack pointer)
// expect-error: cannot return reference to local variable `param` (dangling stack pointer)
// expect-error: cannot return reference to local variable `label` (dangling stack pointer)
// expect-error: `inside` does not live long enough
// An array becomes a pointer to its first element, which is gone after the return. So
// are pointers computed from it, and the function's own copies of its arguments.
struct Label { int n; char text[8]; };

char *from_array(void) { char text[8]; text[0] = 0; return text; }
char *from_member(void) { struct Label s; s.text[0] = 0; return s.text; }
unsigned char *from_cast(void) { char cast[8]; cast[0] = 0; return (unsigned char *)cast; }
const char *from_sum(void) { char moved[8]; moved[0] = 0; return moved + 1; }
char *from_element(int i) { char element[8]; element[0] = 0; return &element[i]; }
char *from_alias(void) {
    char aliased[8];
    char *p = aliased;
    while (p < aliased + 7) *p++ = 'x';
    *p = 0;
    return p - 7;
}
int *from_row(void) { int grid[2][2]; grid[1][0] = 1; return grid[1]; }
const char *from_branch(const char *s) {
    char maybe[8];
    maybe[0] = 0;
    return s ? s : maybe;
}
int *from_param(int param) { return &param; }
char *from_struct_param(struct Label label) { return label.text; }
char *from_struct_pointer(void) {
    struct Label inside;
    struct Label *p = &inside;
    return p->text;
}

int main(void) { return 0; }
