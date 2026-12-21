// `_Bool`: any value but zero becomes 1, wherever a value is converted to one.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

struct Flags { bool a; int n; bool b; bool list[3]; };
struct Small { char c; bool on; short s; };
union View { bool b; unsigned char byte; };

bool global_flag = 0.25;
static bool table[4] = { 2, 0, 'x', 256 };
bool from_null = (void *)0;
bool zero_flag;

bool is_even(int n) { return n % 2 == 0; }
bool low_byte_zero(int n) { return n; }            // 256 is true
bool from_pointer(const char *p) { return p; }
bool from_double(double d) { return d; }
bool from_float(float f) { return f; }
int count(bool a, char b, bool c, long d, bool e, int f, bool g, bool h) {
    return a + b + c + (int)d + e + f + g * 100 + h * 1000;
}
struct Small make(bool on) { struct Small s = { 'q', on, 7 }; return s; }
bool pick(struct Small s) { return s.on; }
int is_set(bool *p) { return *p; }

int main(void) {
    printf("%d %d %d %d\n", global_flag, from_null, zero_flag, (int)sizeof(bool));
    for (int i = 0; i < 4; i++) printf("%d ", table[i]);
    printf("\n%d %d %d %d\n", is_even(3), is_even(4), low_byte_zero(256), low_byte_zero(0));
    printf("%d %d\n", from_pointer("x"), from_pointer(NULL));
    printf("%d %d %d %d %d\n", from_double(0.5), from_double(-0.0), from_double(1e-300),
           from_float(0.1f), from_float(0.0f));
    double zero = 0.0;
    printf("nan %d inf %d\n", from_double(zero / zero), from_double(1 / zero));

    bool b = 256, c = 0.1, d = 0x100000000L, e = !b;
    printf("%d %d %d %d\n", b, c, d, e);
    printf("%d %d %d\n", (bool)3, (bool)0.0, (_Bool)"text");
    char text[4] = "";
    bool has_text = text, has_func = main;
    printf("%d %d\n", has_text, has_func);

    // Arithmetic is done in `int`
    printf("%d %d %d %d\n", b + b, -b, ~b, b << 3);
    printf("%d %d\n", b == 1, b < 2u);
    printf("%d\n", (int)sizeof(b + b));

    // Stepping and compound assignment convert back
    bool s = false;
    printf("%d ", s++); printf("%d ", s); printf("%d ", s++); printf("%d\n", s);
    printf("%d ", s--); printf("%d ", s); printf("%d ", --s); printf("%d ", s); printf("%d\n", ++s);
    b = 1; b += 1; printf("%d ", b);
    b -= 1; printf("%d ", b);
    b |= 6; printf("%d ", b);
    b &= 6; printf("%d ", b);
    b ^= 1; printf("%d ", b);
    b *= 0.5; printf("%d ", b);
    b <<= 9; printf("%d ", b);
    b /= 2; printf("%d\n", b);
    bool x, y;
    x = y = 42;
    int n = x = 42;
    printf("%d %d %d\n", x, y, n);

    struct Flags f = { 5, 5, .list = { 1, 0, 9 } };
    printf("%d %d %d %d%d%d %zu\n", f.a, f.n, f.b, f.list[0], f.list[1], f.list[2], sizeof f);
    f.b = f.n;
    f.list[1] = "yes";
    printf("%d %d\n", f.b, f.list[1]);
    printf("%d %d\n", pick(make(12)), pick(make(0)));
    printf("%d\n", count(3, 4, 0, 5, 6, 7, 8, 0.5));
    printf("%d %d\n", is_set(&b), is_set(&x));
    union View v = { .b = 77 };
    printf("%d\n", v.byte);
    printf("%d %d\n", b ? 10 : 20, x && !b);
    switch (x) { case true: printf("true\n"); break; case false: printf("false\n"); }

    char *p = malloc(4);
    bool ok = p;
    printf("%d\n", ok);
    if (p) p[0] = 0;
    free(p);
    bool (*check)(int) = is_even;
    printf("%d\n", check(10));
    return 0;
}
