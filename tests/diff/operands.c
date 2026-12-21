// Constants folded when compiling, values kept in registers, and `volatile`
#include <limits.h>
#include <setjmp.h>
#include <stdio.h>
struct S { char c; short s; unsigned u : 5; int b : 7; long l; int a[3]; struct S *next; };
static int f(int a, int b, int c, int d, int e, int g, int h) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * g + 7 * h; }
static double fd(double a, float b, int c) { return a * b - c; }
static int six(void) { return 6; }
static jmp_buf env;
static int jumps(void) { volatile int n = 1; int t = 0; if (setjmp(env)) return n + t; n = 5; longjmp(env, 1); }
static struct S make(int n) { struct S s = { (char)n, (short)(n * 300), 9, -3, n * 5000000000L, { n, n + 1, n + 2 }, NULL }; return s; }
typedef volatile int vint;
static int flags(void) { vint x = 3; int y = x + x; x = 4; return y * x; }
static int unary_plus(char c, unsigned short s) { return +c * 2 + (int)sizeof(+c) + (int)sizeof(+s) + +3; }
enum { PLUS = +7 };

int main(void) {
    printf("%d %d %.1f\n", unary_plus(5, 1), PLUS, +2.5);
    int x = 7, y = -3, zero = 0; unsigned u = 0xfffffff0u; long l = LONG_MIN; unsigned char uc = 250; signed char sc = -100; short sh = -30000;
    printf("%d %u %ld %d %d\n", ~0, ~0u, ~0L, -(-5), !0 + !5);
    printf("%d %d %u %u\n", INT_MIN / 2, -7 % 3, 0u - 1, 4000000000u / 7 * 3 >> 2);
    printf("%d %d %d %d\n", (char)300, (unsigned char)-1, (short)70000, (_Bool)256);
    printf("%d %d\n", 1 << 31 >> 31, (int)(1u << 31 >> 31));
    printf("%d %d %d %d\n", uc + 10, (unsigned char)(uc + 10), sc - 100, (signed char)(sc - 100));
    printf("%d %d %u %d %d\n", x / y, x % y, u / 3, sh * 2, sh >> 3);
    printf("%d %d %d %d\n", x << 3, y >> 1, (int)(u >> 28), (int)((l >> 60) & 15));
    printf("%d%d%d%d%d%d\n", x < y, x > y, u > 5, y < 0, (unsigned)y < 5u, l < 0);
    printf("%d %d %d\n", zero ? 1 / zero : 2, zero && 1 % zero, x || 1 / zero);
    int arr[10], *p = arr, *q = arr + 9; for (int i = 0; i < 10; i++) *p++ = i * i; p = arr;
    printf("%ld %d %d %d %d\n", q - p, *(p + 3), p[x], *q, arr[9]); q--; ++p; printf("%d %d\n", *q--, *p++); p += x - 5; printf("%d %d\n", *p, (int)(p - arr)); p -= 2; printf("%d\n", *p);
    struct S s = make(3), *ps = &s; ps->next = ps; ps->u += 30; ps->b -= 70; ps->next->a[x - 5] ^= 0xff; ps->next->next->s++;
    printf("%d %d %d %d %ld %d %d %d\n", ps->c, ps->s, ps->u, ps->b, ps->l, ps->a[0], ps->a[1], ps->a[2]);
    printf("%d\n", f(x, ps->u, ps->a[2], uc, ps->next->s, *p, six()) + f(1, 2, 3, 4, 5, 6, f(1, 2, 3, 4, 5, 6, 7)));
    int (*fp)(void) = six; int (*fs[2])(void) = { six, six }; printf("%d %d %g\n", fp() * fp(), fs[1]() + x, fd(1.5, 2.5f, y) + fd(x, 0.1f, 1));
    double d = 0.1, nan = 0.0 / 0.0; float fl = 3; printf("%g %g %d %d %d\n", d * 3 + fl, -d / fl, nan == nan, nan != nan, !nan);
    if (nan) printf("nan is true\n"); if (d < 1 && !(fl > 3)) printf("fine\n"); while (zero) printf("never\n"); if (1 - 1) printf("never\n"); else printf("else\n");
    long big = 5000000000; printf("%ld %ld %d %d\n", big + 5000000000, big * 2, big == 5000000000, big > 4999999999);
    _Bool t = x; t += 5; t--; printf("%d %d\n", t, t ? 10 : 20);
    int n = 0; do { n++; if (n == 3) continue; if (n > 5) break; } while (1); for (;;) { if (!--n) break; } printf("%d %d %d\n", n, jumps(), flags());
    return 0;
}
