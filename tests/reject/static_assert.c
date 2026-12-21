// expect-error: static assertion failed: "need 64-bit ints"
// expect-error: static assertion failed: "header grew"
// expect-error: static assertion failed: "never"
// expect-error: the `_Static_assert` condition must be a constant
struct Header { char kind; int id; };
_Static_assert(sizeof(int) == 8, "need 64-bit ints");
_Static_assert(sizeof(struct Header) == 5, "header grew");
int main(void) {
    int n = 3;
    {
        _Static_assert(0, "never");
    }
    _Static_assert(n == 3, "not constant");
    return n;
}
