// `_Generic` picks a value by the type of its first operand
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

struct S { int x; unsigned bits : 5; };
struct T { int x; };
enum Color { RED, GREEN };
typedef int Number;

#define NAME(x) _Generic((x), \
    _Bool: "bool", char: "char", signed char: "signed char", unsigned char: "unsigned char", \
    short: "short", unsigned short: "unsigned short", int: "int", unsigned int: "unsigned", \
    long: "long", unsigned long: "unsigned long", long long: "long long", \
    unsigned long long: "unsigned long long", float: "float", double: "double", long double: "long double", \
    char *: "char *", const char *: "const char *", int *: "int *", const int *: "const int *", \
    long *: "long *", long long *: "long long *", void *: "void *", int **: "int **", \
    int (*)(int): "function", int (*)[3]: "array of 3", \
    struct S: "struct S", struct S *: "struct S *", default: "other")
#define ROOT(x) _Generic((x), float: sqrtf, default: sqrt)(x)
#define SHOW(x) printf(_Generic((x), int: "%d\n", long: "%ld\n", double: "%.3f\n", char *: "%s\n", const char *: "%s\n"), x)
#define SIZE(x) _Generic((x), struct S: (x).bits, struct T: 1000)

static int same(int n) { return n; }

int main(void) {
    _Bool b = 1; char c = 1; signed char sc = 1; unsigned char uc = 1; short s = 1; unsigned short us = 1;
    int i = 1, arr[3] = { 0 }, *ip = &i; unsigned u = 1; long l = 1; unsigned long ul = 1;
    long long ll = 1; unsigned long long ull = 1; float f = 2; double d = 2;
    const int ci = 1; const char *cs = "x"; char text[4] = "ab"; const int *cip = &ci;
    struct S st = { 1, 3 }; struct T t = { 2 }; enum Color color = GREEN;
    puts(NAME(b)); puts(NAME(c)); puts(NAME(sc)); puts(NAME(uc)); puts(NAME(s)); puts(NAME(us));
    puts(NAME(i)); puts(NAME(u)); puts(NAME(l)); puts(NAME(ul)); puts(NAME(ll)); puts(NAME(ull));
    puts(NAME(f)); puts(NAME(d)); puts(NAME(ci)); puts(NAME(cs)); puts(NAME(text)); puts(NAME("lit"));
    puts(NAME(cip)); puts(NAME(ip)); puts(NAME(&ip)); puts(NAME(arr)); puts(NAME(&arr)); puts(NAME(&l));
    puts(NAME(&ll)); puts(NAME(st)); puts(NAME(&st)); puts(NAME(t)); puts(NAME(same)); puts(NAME((void *)ip));
    puts(NAME(c + c)); puts(NAME(l + ll)); puts(NAME(ul + ll)); puts(NAME(ull + l)); puts(NAME(ul + l)); puts(NAME(u + l));
    puts(NAME(-ll)); puts(NAME(ll << 1)); puts(NAME(1)); puts(NAME(1u)); puts(NAME(1l)); puts(NAME(1ll));
    puts(NAME(1ull)); puts(NAME(0x80000000)); puts(NAME(3000000000)); puts(NAME(1.0f)); puts(NAME(1.0)); puts(NAME('a'));
    puts(NAME(sizeof(i))); puts(NAME(ip - ip)); puts(NAME((int64_t)1)); puts(NAME((uint8_t)1)); puts(NAME((int8_t)1));
    puts(NAME((size_t)1)); puts(NAME(color)); puts(NAME(RED)); puts(NAME(i < 2)); puts(NAME(!l)); puts(NAME((char)1));
    puts(NAME(1 ? ll : l)); puts(NAME(1 ? i : u)); puts(NAME((Number)1)); puts(NAME(st.bits + 0)); puts(NAME(c++));
    printf("%.3f %.3f %zu\n", ROOT(f), ROOT(d), sizeof(ROOT(f)));
    SHOW(i); SHOW(l); SHOW(d); SHOW(cs); SHOW(text);
    printf("%d %d\n", SIZE(st), _Generic(t, struct S: 1, struct T: t.x + 5));
    printf("%d %d\n", _Generic(i++, int: 1, default: 2), i);       // Not evaluated
    _Generic(i, int: i, default: l) = 77;
    int sized[_Generic(l, long: 3, default: 4)];
    int *none = _Generic(i, int: 0, default: ip);
    printf("%d %zu %d\n", i, sizeof(sized) / sizeof(int), none == NULL);
    printf("%s\n", _Generic(i, int: _Generic(d, double: "inner", default: "no"), default: "outer"));
    return 0;
}
