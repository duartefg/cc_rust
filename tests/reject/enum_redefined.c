// expect-error: redefinition of `enum Color`
enum Color { RED, GREEN };
enum Color { BLUE };

int main(void) {
    return RED;
}
