// expect-error: `Value` is declared as a struct, not a union
struct Value { int i; };

int main(void) {
    union Value v;
    return 0;
}
