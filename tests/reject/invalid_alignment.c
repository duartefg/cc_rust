// expect-error: an alignment must be a positive power of 2
// expect-error: the alignment must be a constant
// expect-error: alignment is too large
// expect-error: array elements of type `int` would be misaligned: its size is 4 and its alignment 16
int a __attribute__((aligned(12)));
int b __attribute__((aligned(a)));
int c __attribute__((aligned(1 << 29)));
typedef int wide_int __attribute__((aligned(16)));
wide_int d[4];

int main(void) {
    return 0;
}
