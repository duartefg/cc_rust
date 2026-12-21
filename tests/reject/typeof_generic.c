// expect-error: `_Generic` has no value for type `long long`
// expect-error: `_Generic` has type `int` twice
// expect-error: `_Generic` has more than one `default`
// expect-error: cannot take the type of bit-field `bits`
// expect-error: cannot find value `later` in this scope
// expect-error: a statement expression is only allowed inside a function
// expect-error: the length of `list` is not known yet in this `typeof`
// expect-error: mismatched types in variable initializer: expected `int`, found `void`
#include <stddef.h>
struct S { int bits : 3; };
typedef typeof(later) Later;
int later;
int list[] = { 1, 2 };
typedef typeof(list) List;
int global = ({ 1; });
int main(void) {
    long long ll = 1;
    struct S s = { 1 };
    int a = _Generic(ll, int: 1, long: 2);
    int b = _Generic(a, int: 1, const int: 2, signed: 3);
    int c = _Generic(a, default: 1, default: 2);
    typeof(s.bits) d = 1;
    int e = ({ if (a) b++; });
    return a + b + c + d + e;
}
