// Structs passed and returned by value, against gcc: every size and register class,
// nested calls, stack arguments, and structs shared with libc
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

struct Tiny { char c; };
struct Three { char c[3]; };
struct Point { double x, y; };
struct Vec3 { float x, y, z; };
struct Mixed { int id; double weight; };
struct Pair { long a, b; };
struct Big { long v[5]; };
struct Odd { char bytes[19]; };
struct Outer { struct Vec3 in; char tag; };
union Num { long i; double d; };
struct Empty { };
typedef struct Later Later;
Later make_later(long n);
struct Later { long a, b, c; };
struct Owner { int *data; int count; long pad; };

struct Tiny tiny(struct Tiny t) { t.c += 1; return t; }
struct Three three(struct Three t) { t.c[2] += 1; return t; }
struct Point swap(struct Point p) { struct Point r; r.x = p.y; r.y = p.x; return r; }
struct Vec3 scale(struct Vec3 v, float k) { v.x *= k; v.y *= k; v.z *= k; return v; }
struct Mixed mixed(struct Mixed m) { m.id += 1; m.weight += 0.5; return m; }
struct Pair add(struct Pair p, struct Pair q) { p.a += q.a; p.b += q.b; return p; }
struct Big big(struct Big b, int i) { b.v[i] = 100; return b; }
struct Odd odd(struct Odd o) { o.bytes[18] += 1; return o; }
struct Outer outer(struct Outer o) { o.in.y = 9; o.tag = 'z'; return o; }
union Num num(union Num n) { n.i += 1; return n; }
Later make_later(long n) { Later l; l.a = n; l.b = n + 1; l.c = n + 2; return l; }
int with_empty(int a, struct Empty e, int b) { return a * 10 + b; }
struct Empty empty(void) { struct Empty e; return e; }

// The pair does not fit in the one register left, so it goes on the stack; `last` still
// takes the register
long spill(long a, long b, long c, long d, long e, struct Pair p, long last, struct Big x) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + p.a * 6 + p.b * 7 + last * 8 + x.v[4] * 9;
}

struct Big sum(struct Big start, int n, ...) {
    va_list ap;
    va_start(ap, n);
    for (int i = 0; i < n; i += 1) {
        start.v[i % 5] += va_arg(ap, long);
        start.v[0] += va_arg(ap, double);
    }
    va_end(ap);
    return start;
}

struct Pair fib(int n) {
    struct Pair p;
    if (n == 0) { p.a = 0; p.b = 1; return p; }
    p = fib(n - 1);
    struct Pair next;
    next.a = p.b;
    next.b = p.a + p.b;
    return next;
}

struct Pair at(const struct Pair *p, int i) { return p[i]; }

struct Owner make_owner(int n) {
    struct Owner o;
    o.data = malloc(sizeof(int));
    if (!o.data) exit(1);
    *o.data = n;
    o.count = 1;
    o.pad = n;
    return o;
}

int main(void) {
    struct Tiny t; t.c = 'a';
    struct Three h; h.c[0] = 1; h.c[1] = 2; h.c[2] = 3;
    printf("%c %d%d%d\n", tiny(tiny(t)).c, three(h).c[0], three(h).c[1], three(three(h)).c[2]);

    struct Point p; p.x = 1.5; p.y = 2.5;
    struct Vec3 v; v.x = 1; v.y = 2; v.z = 3;
    struct Mixed m; m.id = 7; m.weight = 0.25;
    printf("%.1f %.1f %.1f\n", swap(p).x, swap(p).y, swap(swap(p)).x);
    v = scale(v, 2);
    printf("%.1f %.1f %.1f\n", v.x, v.y, scale(v, 0.5f).z);
    m = mixed(mixed(m));
    printf("%d %.2f\n", m.id, m.weight);

    struct Pair a, b; a.a = 1; a.b = 2; b.a = 10; b.b = 20;
    struct Pair c = add(add(a, b), add(b, b));
    printf("%ld %ld, %ld %ld\n", c.a, c.b, a.a, a.b);

    struct Big x;
    for (int i = 0; i < 5; i += 1) x.v[i] = i;
    struct Big y = big(big(x, 1), 4);
    for (int i = 0; i < 5; i += 1) printf("%ld/%ld ", x.v[i], y.v[i]);
    x = big(x, 0);
    printf("%ld %ld\n", x.v[0], x.v[1]);

    struct Odd o;
    for (int i = 0; i < 19; i += 1) o.bytes[i] = i;
    o = odd(o);
    printf("%d %d %d\n", o.bytes[0], o.bytes[17], o.bytes[18]);

    struct Outer q; q.in = v; q.tag = 'a';
    q = outer(q);
    printf("%.1f %.1f %.1f %c\n", q.in.x, q.in.y, q.in.z, q.tag);
    union Num n; n.i = 41;
    printf("%ld\n", num(n).i);
    printf("%ld %d\n", make_later(5).c, with_empty(1, empty(), 2));

    printf("%ld\n", spill(1, 2, 3, 4, 5, a, 8, y));
    struct Big s = sum(y, 7, 1L, 1.0, 2L, 2.0, 3L, 3.0, 4L, 4.0, 5L, 5.0, 6L, 6.0, 7L, 7.0);
    printf("%ld %ld %ld\n", s.v[0], s.v[1], s.v[4]);
    printf("%ld\n", fib(50).a);

    struct Pair list[2];
    list[0] = a; list[1] = b;
    printf("%ld %d\n", at(list, 1).b, 1 ? (int)add(a, b).a : 0);
    div_t d = div(17, 5);
    ldiv_t l = ldiv(-17, 5);
    printf("%d %d %ld %ld\n", d.quot, d.rem, l.quot, l.rem);

    struct Owner w = make_owner(3);
    printf("%d %d %ld\n", w.data ? *w.data : 0, w.count, w.pad);
    return 0;
}
