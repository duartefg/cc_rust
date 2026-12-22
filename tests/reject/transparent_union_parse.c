// expect-error: `transparent_union` belongs on the definition of the union
// expect-error: `transparent_union` is only supported on a union or typedef at file scope
// `transparent_union` where it is not supported: on a union that is only named, and on a
// typedef in a function
union Later;
union __attribute__((transparent_union)) Later *later;

int main(void) {
    typedef union { int *ip; } Local __attribute__((transparent_union));
    return 0;
}
