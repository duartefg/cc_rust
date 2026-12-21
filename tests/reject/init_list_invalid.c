// expect-error: too many initializers for `int[2]`
// expect-error: too many initializers for `struct Point`
// expect-error: array size must be greater than zero
// expect-error: array index 2 is outside of `int[2]`
// expect-error: `int[2]` cannot be initialized from a single value
// expect-error: this string has 3 characters, but the array has room for 2
// expect-error: no field `z` on type `struct Point`
// expect-error: `int` has no members to initialize
// expect-error: cannot index into `struct Point`
// expect-error: `int` takes a single value
// expect-error: a flexible array member cannot be initialized
// expect-error: a bit-field can only be initialized to `0` for now
// expect-error: mismatched types in global initializer: expected `int`, found `struct Point`
// expect-error: the initializer of global `calls` is not a constant
// expect-error: conflicting types for `shared`: declared as `int[2]`, now `int[3]`
// expect-error: mismatched types in variable initializer: expected `int*`, found `int`
struct Point { int x, y; };
struct Text { int len; char text[]; };
struct Flags { unsigned a : 3; };
int f(void);

int many[2] = { 1, 2, 3 };
struct Point three = { 1, 2, 3 };
int none[] = {};
int outside[2] = { [2] = 1 };
int single[2] = 5;
char small[2] = "abc";
struct Point unknown = { .z = 1 };
struct Point deep = { .x.y = 1 };
struct Point indexed = { [0] = 1 };
int twice = { 1, 2 };
struct Text flexible = { 1, "a" };
struct Flags bits = { 1 };
struct Point origin;
struct Point whole = { origin };
int calls[] = { f() };
extern int shared[2];
int shared[] = { 1, 2, 3 };

int main(void) {
    int n = 1;
    int *p[] = { &n, n };
    return *p[0];
}
