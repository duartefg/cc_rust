// expect-error: typedef `Size` is redefined with a different type
// expect-error: redefinition of `value` in the same scope
// expect-error: `Kind` is already a typedef in this block
// expect-error: mismatched types in variable initializer: expected `char*`, found `(anonymous struct #1)`
typedef struct { int x; } Outer;
int main(void) {
    typedef int Size;
    typedef int Size;           // Same type: allowed
    typedef long Size;
    int value = 0;
    typedef int value;
    typedef char Kind;
    int Kind = 1;
    {
        typedef char *Text;
        Text t = 0;
        Outer o = { 1 };
        Text bad = o;
    }
    return value + Kind;
}
