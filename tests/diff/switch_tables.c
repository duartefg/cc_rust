// `switch` statements that become jump tables, binary searches, or both
#include <limits.h>
#include <stdio.h>

static int dense(int n) {
    switch (n) {
        case 0: return 10; case 1: return 11; case 2: return 12; case 3:
        case 4: return 14; case 6: return 16; case 7: n += 5; break; default: return -1; case 9: return 19;
    }
    return n;
}
static int negative(int n) {
    switch (n) { case -3: return 1; case -2: return 2; case -1: return 3; case 0: return 4; case 1: return 5; case 2: return 6; }
    return 0;
}
static int limits(int n) {
    switch (n) {
        case INT_MIN: return 1; case INT_MIN + 1: return 2; case INT_MIN + 2: return 3; case INT_MIN + 3: return 4;
        case INT_MIN + 4: return 5; case INT_MAX: return 6; case INT_MAX - 1: return 7; case INT_MAX - 2: return 8;
        case INT_MAX - 3: return 9; case INT_MAX - 4: return 10; case 0: return 11;
    }
    return 0;
}
static int sparse(long n) {
    switch (n) {
        case 1: return 1; case 100: return 2; case 10000: return 3; case 1000000: return 4; case 100000000: return 5;
        case 10000000000: return 6; case 1000000000000: return 7; case LONG_MAX: return 8; case LONG_MIN: return 9;
        case -100: return 10; case 5000000000: return 11;
    }
    return 0;
}
static int unsigned_long(unsigned long n) {
    switch (n) {
        case ULONG_MAX: return 1; case ULONG_MAX - 1: return 2; case ULONG_MAX - 2: return 3; case 0: return 4;
        case 1: return 5; case 2: return 6; case 1UL << 63: return 7; case (1UL << 63) - 1: return 8;
        case (1UL << 63) + 1: return 9;
    }
    return 0;
}
static int unsigned_int(unsigned n) {
    switch (n) {
        case 0xffffffffu: return 1; case 0xfffffffeu: return 2; case 0xfffffffdu: return 3; case 0xfffffffcu: return 4;
        case 0xfffffffbu: return 5; case 0x80000000u: return 6; case 0: return 7;
    }
    return 0;
}
static int chars(char c) {
    switch (c) {
        case 'a': case 'e': case 'i': case 'o': case 'u': return 1; case '0': case '1': case '2': case '3': return 2;
        case '\n': case ' ': case '\t': return 3; case '\xff': return 4;
    }
    return 0;
}
static int bytes(unsigned char c) { switch (c) { case 251: return 1; case 252: return 2; case 253: return 3; case 254: return 4; case 255: return 5; } return 0; }
static int nested(int a, int b) {
    int t = 0;
    for (int i = 0; i < 8; i++) {
        switch (a + i) {
            case 0: case 1: case 2: continue;
            case 3:
                switch (b) { case 0: t += 1; break; case 1: t += 2; case 2: t += 4; break; case 3: goto out; case 4: return t; case 5: t = -t; }
                break;
            case 4: t += 100; case 5: t += 1000; break;
            case 6: b++; break;
        }
        t += i;
    }
out:
    return t;
}
static int calls;
static int next(void) { return ++calls; }

int main(void) {
    for (int i = -5; i < 14; i++) printf("%d %d %d\n", i, dense(i), negative(i));
    for (int i = -7; i < 7; i++) printf("%d %d ", limits((int)((unsigned)INT_MIN + (unsigned)i)), limits(i));
    long longs[] = { 0, 1, 2, 99, 100, 10000, 1000000, 100000000, 10000000000, 1000000000000, LONG_MAX, LONG_MIN,
                     LONG_MAX - 1, LONG_MIN + 1, -100, -1, 5000000000, 5000000000 - (1L << 32), 1 + (1L << 32) };
    for (unsigned i = 0; i < sizeof longs / sizeof longs[0]; i++) printf("%d ", sparse(longs[i]));
    for (unsigned long i = 0; i < 9; i++) printf("%d %d ", unsigned_long(i - 4), unsigned_long((1UL << 63) + i - 4));
    for (unsigned i = 0; i < 12; i++) printf("%d %d ", unsigned_int(i - 6), unsigned_int(0x80000000u + i - 6));
    for (int i = 0; i < 256; i++) printf("%d%d", chars((char)i), bytes((unsigned char)i));
    printf("\n");
    for (int a = -4; a < 7; a++) for (int b = -1; b < 7; b++) printf("%d ", nested(a, b));
    switch (next()) { case 1: case 2: case 3: case 4: case 5: case 6: printf("\ncalls %d\n", calls); }
    return 0;
}
