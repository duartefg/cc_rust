// expect-error: cannot assign to non-lvalue expression
enum { LIMIT = 4 };

int main(void) {
    LIMIT = 5;
    return 0;
}
