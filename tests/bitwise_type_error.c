// Bitwise operators and `%` require integer operands.
int main(void) {
    double d = 1.5;
    int i = 3;
    int a = d & 1;
    d %= 2;
    return a + i;
}
