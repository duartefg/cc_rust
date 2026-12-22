// expect-error: only a union can be transparent
// expect-error: the members of a transparent union must all be pointers or integers of the same size
// expect-error: the members of a transparent union must all be pointers or integers of the same size
// expect-error: mismatched argument type: expected one of `int*`, `long*`, found `double`
// expect-error: mismatched argument type: expected one of `int*`, `long*`, found `char*`
// Wrong uses of `transparent_union`, and arguments that fit no member
struct NotUnion { int *p; } __attribute__((transparent_union));
union Mixed { int i; long l; } __attribute__((transparent_union));
union Floating { float f; int i; } __attribute__((transparent_union));

typedef union { int *ip; long *lp; } PtrArg __attribute__((transparent_union));
static int first(PtrArg a) { return *a.ip; }

int main(void) {
    char c = 0;
    int n = first(1.5) + first(&c);
    return n;
}
