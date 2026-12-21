// expect-error: an alignment must be a positive power of 2
// expect-error: cannot take the alignment of `void`
// expect-error: cannot take the alignment of bit-field `flag`
// expect-error: redefinition of `struct Pt`
// expect-error: mismatched types in variable initializer: expected `struct Pt (line 15)`, found `struct Pt`
struct Pt { int x, y; };
struct Bits { unsigned flag : 1; };
int main(void) {
    _Alignas(3) int odd = 0;
    unsigned long v = _Alignof(void);
    struct Bits b = { 1 };
    unsigned long f = _Alignof(b.flag);
    struct Pt outer = { 1, 2 };
    {
        struct Pt { long x, y; };
        struct Pt { long x, y; };
        struct Pt inner = outer;      // A different type, with the same name
        return (int)inner.x + odd + (int)v + (int)f;
    }
}
