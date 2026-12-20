// Bitwise operators, shifts, `~`, C precedence, and every compound assignment.
int printf(const char *fmt, int a, int b, int c);

int main(void) {
    // & | ^ << >> ~, including arithmetic right shift of a negative value
    int ops = (12 & 10) + (12 | 10) + (12 ^ 10) + (1 << 10) + (1024 >> 3) + (-16 >> 2) + ~(-6);

    // C precedence: `&` binds looser than `==`, `<<` looser than `+`,
    // and `|` < `^` < `&`
    int prec = (3 & 1 == 1) + (1 << 2 + 1) + (1 | 6 ^ 3 & 5);

    // Every compound assignment operator
    int x = 17;
    x %= 5;  int r = x;          // 2
    x = 12;
    x &= 10; r = r * 100 + x;    // 8
    x |= 5;  r = r * 100 + x;    // 13
    x ^= 1;  r = r * 100 + x;    // 12
    int s = x;
    s <<= 3;                     // 96
    s >>= 2;                     // 24
    s += 3; s -= 1; s *= 4; s /= 8;  // 13

    // Hex literals with `F` digits are integers; mask with `~`
    int m = 0xFF;
    m &= ~0x0F;                  // 240

    printf("ops=%d prec=%d r=%d", ops, prec, r);
    printf(" s=%d m=%d\n", s, m, 0);
    return 0;
}
