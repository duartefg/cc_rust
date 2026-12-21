// expect-error: `__attribute__((vector_size))` is not supported
// expect-error: `aligned` is not supported on a parameter
// expect-error: `aligned` is not supported on a function
// Attributes that change a layout are refused where they cannot be honored, not ignored
typedef float Vec __attribute__((__vector_size__(16)));

int narrow(int x __attribute__((aligned(16))));
int entry(void) __attribute__((aligned(32)));

int main(void) {
    return 0;
}
