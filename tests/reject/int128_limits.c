// expect-error: an `__int128` bit-field is not supported yet
// expect-error: the initializer of global `big_init` is not a constant
// expect-error: the initializer of global `from_float` is not a constant
// expect-error: a `switch` on an `__int128` is not supported yet
// expect-error: the `_Static_assert` condition must be a constant
// `__int128` is not supported yet in a `switch`, a bit-field or a constant expression, and
// a global's value must be one of another integer type converted to it
typedef __int128 i128;
int arr[4];
i128 big_init = (i128)1 << 70;
i128 from_float = 1e30;
struct B { i128 bits : 3; };
int f(i128 w) {
    switch (w) { case 1: return 1; }
    return (int)w;
}
_Static_assert((i128)1 == 1, "constant");
int main(void) { return 0; }
