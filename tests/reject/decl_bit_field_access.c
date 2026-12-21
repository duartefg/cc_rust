// expect-error: cannot take the address of bit-field `ready`
// expect-error: cannot take the size of bit-field `ready`
// expect-error: cannot assign to `const`-qualified variable
// expect-error: mismatched types: expected `unsigned int`, found `char*`
// expect-error: mismatched types in variable initializer: expected `unsigned int`, found `char* const`
// expect-error: a bit-field of this type must be 0 to 8 bits wide
struct Flags { unsigned ready : 1; const int fixed : 2; };
struct Wide { char c : 9; };

int main(int argc, char **argv) {
    struct Flags f = { 1, 1 };
    unsigned *p = &f.ready;
    unsigned long n = sizeof(f.ready);
    f.fixed = 2;
    f.ready = argv[0];
    struct Flags g = { "yes" };
    return 0;
}
