// expect-error: `#pragma pack` is not supported yet
// Packing would change struct layouts, so it is refused rather than ignored
#pragma pack(1)
struct Packed {
    char c;
    int i;
};

int main(void) {
    return 0;
}
