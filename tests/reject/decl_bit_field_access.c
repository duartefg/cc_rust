// expect-error: bit-field `ready` cannot be read or written yet
// expect-error: a bit-field of this type must be 0 to 8 bits wide
struct Flags {
    int ready : 1;
    unsigned char wide : 9;
};

int main(void) {
    struct Flags f;
    f.ready = 1;
    return 0;
}
