// `__int128` arithmetic: on the two 64-bit halves, and through libgcc for multiplication,
// division, shifts and floating point, as gcc does. SQLite multiplies with it.
#include <stdio.h>
#include <stdint.h>

typedef __int128 i128;
typedef unsigned __int128 u128;

static void show(const char *label, u128 v) {
    printf("%-10s %016llx%016llx\n", label, (unsigned long long)(v >> 64), (unsigned long long)v);
}

// Decimal digits of `v`
static void show_dec(const char *label, i128 v) {
    char buf[48];
    int n = sizeof buf - 1;
    buf[n] = 0;
    int negative = v < 0;
    u128 u = negative ? -(u128)v : (u128)v;
    do {
        buf[--n] = (char)('0' + (int)(u % 10));
        u /= 10;
    } while (u);
    if (negative) buf[--n] = '-';
    printf("%-10s %s\n", label, buf + n);
}

// SQLite's sqlite3Multiply128
static uint64_t multiply(uint64_t a, uint64_t b, uint64_t *lo) {
    u128 r = (u128)a * b;
    *lo = (uint64_t)r;
    return (uint64_t)(r >> 64);
}

struct account { int id; i128 balance; };

static struct account deposit(struct account a, i128 amount) {
    a.balance += amount;
    return a;
}

static i128 sum(int n, i128 a, i128 b, i128 c, i128 d) {   // `d` goes on the stack
    return a + b + c + d + n;
}

i128 global_neg = -5;
u128 global_max = ~0ULL;
static i128 zero;

int main(void) {
    u128 a = ((u128)0x0123456789abcdefULL << 64) | 0xfedcba9876543210ULL;
    u128 b = 0xffffffffffffffffULL;
    show("a", a);
    show("a + b", a + b);
    show("a - b", a - b);
    show("b - a", b - a);
    show("a * b", a * b);
    show("a / 7", a / 7);
    show("a % 1000", a % 1000);
    show("a << 4", a << 4);
    show("a << 100", a << 100);
    show("a >> 68", a >> 68);
    show("a & b", a & b);
    show("a | b", a | b);
    show("a ^ b", a ^ b);
    show("~a", ~a);
    show("-a", -a);

    i128 s = -(i128)a / 3;
    show_dec("s", s);
    show_dec("s >> 5", s >> 5);
    show_dec("s % 11", s % 11);
    show_dec("s * -2", s * -2);
    printf("%d %d %d %d %d %d\n", a > b, s < 0, s < -1, (i128)b > (i128)-1, a == a + 0, s != s);
    printf("%d %d %d\n", (u128)s > a, (i128)a > s, b <= (u128)b);

    uint64_t lo, hi = multiply(0xdeadbeefcafebabeULL, 0x0123456789abcdefULL, &lo);
    printf("multiply %016llx %016llx\n", (unsigned long long)hi, (unsigned long long)lo);

    i128 n = 1;
    for (int i = 0; i < 30; i++) n *= 7;
    show_dec("7^30", n);
    n++;
    n -= 2;
    n <<= 1;
    n >>= 3;
    n |= 1;
    n %= 1000000007;
    show_dec("ops", n);
    i128 old = n--;
    show_dec("old", old);

    double d = (double)a;
    float f = (float)s;
    printf("%.6g %.6g %.6g\n", d, (double)f, (double)(u128)1e30);
    show_dec("from 1e20", (i128)1e20);
    show_dec("from -2.5", (i128)-2.5);

    int small = (int)s;
    unsigned char c = (unsigned char)a;
    _Bool nonzero = (_Bool)(a >> 120), zero_bool = (_Bool)zero;
    printf("%d %u %d %d\n", small, c, nonzero, zero_bool);
    if (a && !zero) printf("conditions\n");
    while (zero) zero--;
    printf("%s\n", s ? "s is true" : "s is false");

    struct account acc = { 7, -100 };
    acc = deposit(acc, (i128)1 << 70);
    show_dec("balance", acc.balance);
    show_dec("sum", sum(3, 1, -2, 3, (i128)-4 << 64));
    show_dec("globals", global_neg + (i128)global_max + zero);

    i128 table[3] = { 1, -1, (i128)1 << 100 };
    i128 *p = &table[1];
    *p *= 9;
    p[1] >>= 98;
    show_dec("table", table[0] + table[1] + table[2]);
    i128 at = 2;
    int digits[4] = { 3, 1, 4, 1 };
    int *q = digits + at;
    printf("index %d %d %d\n", digits[at], *q, *(q - (i128)1));
    printf("%zu %zu\n", sizeof(i128), _Alignof(u128));
    return 0;
}
