// Bit manipulation, shifts, and integer arithmetic edge cases (no UB).
int printf(const char *fmt, ...);

int popcount(int x) {
    int c = 0;
    while (x != 0) {
        c += x & 1;
        x = x >> 1;
        x = x & 0x7fffffff;
    }
    return c;
}

int reverse_bits16(int x) {
    int r = 0;
    for (int i = 0; i < 16; i++) {
        r = (r << 1) | ((x >> i) & 1);
    }
    return r;
}

int gcd(int a, int b) {
    while (b != 0) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int main() {
    printf("popcount: %d %d %d\n", popcount(0), popcount(255), popcount(0x12345678));
    printf("reverse16: %d %d\n", reverse_bits16(1), reverse_bits16(0x00f0));
    printf("gcd: %d %d %d\n", gcd(48, 18), gcd(17, 5), gcd(1071, 462));
    int x = -100;
    printf("signed: %d %d %d %d\n", x / 7, x % 7, x >> 2, -x >> 2);
    int m = 0xff00;
    m ^= 0x0ff0;
    m |= 1;
    m &= ~0x10;
    m <<= 2;
    m >>= 1;
    printf("compound bits: %d %x\n", m, m);
    char c = 200;
    int ci = c;
    printf("char wrap: %d %d\n", ci, c + 1);
    return popcount(m);
}
