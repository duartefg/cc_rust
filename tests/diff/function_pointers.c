// Function pointers: values, calls, every way of naming a function, and callbacks from libc
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*binop)(int, int);
typedef int unary_fn(int);

struct Small { int a; float b; };
struct Big { long v[5]; };
struct Later;

struct Shape {
    const char *name;
    double (*area)(const struct Shape *self);
    double w, h;
};

struct Maker {
    struct Later (*make)(int);
    binop ops[3];
};

struct Later { int n; long pad[4]; };

static int add(int a, int b) { return a + b; }
static int sub(int a, int b) { return a - b; }
static int mul(int a, int b) { return a * b; }
static int twice(int x) { return 2 * x; }
static int negate(int x) { return -x; }

// Initialized globals hold the address of a function
binop global_op = add;
static binop static_op = &sub;
int (*libc_op)(const char *) = puts;
binop unset_op;
binop table[4];

static double rect_area(const struct Shape *s) { return s->w * s->h; }
static double tri_area(const struct Shape *s) { return s->w * s->h / 2; }
static struct Later make_later(int n) {
    struct Later l;
    l.n = n;
    l.pad[3] = n * 100L;
    return l;
}

static binop pick(char c) {
    switch (c) {
        case '+': return add;
        case '-': return &sub;
        case '*': return *mul;
    }
    return 0;
}

// The same without a typedef
static int (*pick_unary(int neg))(int) { return neg ? negate : twice; }

static int apply(int f(int), int x) { return f(x); }
static int apply_named(unary_fn *f, int x) { return (*f)(x); }
static int fold(const int *v, int n, int init, binop op) {
    int acc = init;
    for (int i = 0; i < n; i++) acc = op(acc, v[i]);
    return acc;
}

static struct Small small_of(int a, float b) { struct Small s; s.a = a; s.b = b; return s; }
static struct Big big_of(long x) { struct Big b; for (int i = 0; i < 5; i++) b.v[i] = x + i; return b; }
static long many(char a, short b, int c, long d, unsigned e, long f, int g, double h, struct Big i, float j, int k) {
    return a + b * 2 + c * 3 + d * 5 + e * 7 + f * 11 + g * 13 + (long)(h * 17) + i.v[4] * 19 + (long)(j * 23) + k * 29;
}
static double mean(int n, ...) {
    va_list ap;
    va_start(ap, n);
    double total = 0;
    for (int i = 0; i < n; i++) total += va_arg(ap, double);
    va_end(ap);
    return total / n;
}
static int run_all(int n, ...) {
    va_list ap;
    va_start(ap, n);
    int x = 1;
    for (int i = 0; i < n; i++) x = va_arg(ap, unary_fn *)(x + i);
    va_end(ap);
    return x;
}

static int by_value(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return x < y ? -1 : x > y;
}
static int by_value_desc(const void *a, const void *b) { return by_value(b, a); }

static int signals;
static void on_signal(int sig) {
    signal(sig, on_signal);   // System V `signal` resets the handler each time
    signals += sig == SIGUSR1 ? 1 : 100;
}

static void bump(void *counter) { *(int *)counter += 1; }
static void each(int n, void (*visit)(void *), void *ctx) { while (n-- > 0) visit(ctx); }

static int fact_with(int (*self)(int, int), int n) { return n <= 1 ? 1 : self(n, n - 1); }
static int fact_step(int n, int m) { return n * fact_with(fact_step, m); }

int main(void) {
    binop op = add;
    printf("%d %d %d %d\n", op(2, 3), (*op)(2, 3), (**op)(2, 3), (&add)(2, 3));
    printf("%d %d\n", (*add)(4, 5), (***mul)(4, 5));
    op = mul;
    printf("%d %d\n", op(op(2, 3), op(4, 5)), pick('-')(9, 4));
    printf("%d %d\n", pick_unary(0)(21), pick_unary(1)(21));
    printf("%d %d\n", apply(twice, 8), apply_named(negate, 8));

    int values[6];
    for (int i = 0; i < 6; i++) values[i] = (i * 7 + 3) % 10;
    printf("%d %d\n", fold(values, 6, 0, add), fold(values, 6, 1, sub));

    // Comparisons and truth
    binop none = pick('?');
    printf("%d%d%d%d", none == 0, none == NULL, !none, none != add);
    printf("%d%d%d%d\n", op == mul, op == &mul, op ? 1 : 0, op && none);
    if (none) printf("not reached %d\n", none(1, 2));
    none = values[0] > 100 ? add : NULL;
    printf("%d\n", none == NULL);
    printf("%d\n", (values[1] == 0 ? add : sub)(10, 3));

    // Globals: read into a local, then checked
    binop g = global_op, s = static_op;
    if (g && s) printf("%d %d\n", g(7, 2), s(7, 2));
    int (*say)(const char *) = libc_op;
    if (say) say("through puts");
    printf("%d\n", unset_op == 0);
    global_op = mul;
    g = global_op;
    if (g != 0) printf("%d\n", g(7, 2));

    // Arrays, structs, pointers to function pointers
    table[0] = add; table[1] = sub; table[2] = mul; table[3] = table[1];
    for (int i = 0; i < 4; i++) printf("%d ", table[i](12, 4));
    binop *cursor = table;
    printf("%d %d\n", (*cursor)(1, 1), cursor[2](6, 7));
    struct Shape shapes[2];
    shapes[0].name = "rect"; shapes[0].area = rect_area; shapes[0].w = 3; shapes[0].h = 4;
    shapes[1].name = "tri";  shapes[1].area = tri_area;  shapes[1].w = 3; shapes[1].h = 4;
    for (int i = 0; i < 2; i++) {
        const struct Shape *sh = &shapes[i];
        printf("%s %.2f %.2f\n", sh->name, sh->area(sh), shapes[i].area(&shapes[i]));
    }
    struct Maker maker;
    maker.make = make_later;
    maker.ops[1] = sub;
    struct Later later = maker.make(7);
    printf("%d %ld %d %d\n", later.n, later.pad[3], maker.make(8).n, maker.ops[1](5, 9));
    printf("%d %d\n", (int)sizeof(op), (int)sizeof(maker.ops));

    // The whole calling convention, through a pointer
    struct Small (*sf)(int, float) = small_of;
    struct Big (*bf)(long) = big_of;
    long (*mf)(char, short, int, long, unsigned, long, int, double, struct Big, float, int) = many;
    double (*vf)(int, ...) = mean;
    printf("%d %.2f\n", sf(4, 1.5f).a, sf(4, 1.5f).b);
    printf("%ld\n", bf(10).v[4]);
    printf("%ld\n", mf(1, -2, 3, -4, 5, 6, -7, 8.5, bf(3), 2.5f, 11));
    printf("%.3f\n", vf(3, 1.0, 2.5, 4.0));
    printf("%d\n", run_all(3, twice, negate, twice));
    int (*print)(const char *, ...) = printf;
    print("%s %d %.1f\n", "indirect printf", 42, 2.5);

    // libc calls back
    int (*order[2])(const void *, const void *);
    order[0] = by_value; order[1] = by_value_desc;
    for (int k = 0; k < 2; k++) {
        qsort(values, 6, sizeof(values[0]), order[k]);
        for (int i = 0; i < 6; i++) printf("%d ", values[i]);
        printf("\n");
    }
    void (*old)(int) = signal(SIGUSR1, on_signal);
    raise(SIGUSR1);
    raise(SIGUSR1);
    printf("%d %d %d\n", signals, old == SIG_DFL, old == SIG_ERR);
    old = signal(SIGUSR1, SIG_IGN);
    raise(SIGUSR1);
    printf("%d %d %d\n", signals, old == on_signal, signal(SIGUSR1, SIG_DFL) == SIG_IGN);

    int count = 0;
    each(5, bump, &count);
    printf("%d %d\n", count, fact_with(fact_step, 6));

    // Casts between function pointer types and back, and through `void *`
    void (*generic)(void) = (void (*)(void))twice;
    void *raw = (void *)twice;
    printf("%d %d %d\n", ((int (*)(int))generic)(50), ((unary_fn *)raw)(51), (void *)generic == raw);

    // Ownership moves through a pointer to a function as it does through the function
    void (*release)(void *) = free;
    char *copy = malloc(16);
    if (!copy) return 1;
    copy[0] = 'k'; copy[1] = 0;
    printf("%s\n", copy);
    release(copy);
    return 0;
}
