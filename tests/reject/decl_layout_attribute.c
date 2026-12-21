// expect-error: `__attribute__((packed))` is not supported
// Attributes that change a type's layout are refused, not silently ignored
struct Wire {
    char tag;
    int value;
} __attribute__((packed));

int main(void) {
    return 0;
}
