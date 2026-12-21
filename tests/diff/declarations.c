// Declaration syntax that libc headers use: storage classes, several declarators per
// declaration, unions, struct definitions inside other declarations, bit-field layout,
// function types, constant array sizes, and GNU `__attribute__` / `__asm__` / `__restrict`.
#include <stdarg.h>

int printf(const char *__restrict fmt, ...) __attribute__((__nonnull__(1)));
int printf(const char *__restrict fmt, ...);   // Redeclaring with the same type is fine
extern int puts(const char *s);
int say(const char *s) __asm__("" "puts");     // Calls `puts` under another name
unsigned long strlen(const char *) __attribute__((__pure__));
int sprintf(char *__restrict, const char *__restrict, ...);

// --- Globals: several per declaration, extern, static ---
int g_a = 1, g_b, *g_p, g_arr[2 * 3 + 1];
extern int g_later;                 // Defined further down
static int s_count = 5;
static double s_rate = 0.5, s_other;
extern int g_twice;
extern int g_twice;
int g_twice = 7;

static int bump(void);              // Internal linkage, defined below
static int bump(void) { s_count += 1; return s_count; }

// --- Unions ---
union Word {
    unsigned int u;
    unsigned char bytes[4];
    float f;
};

union Mixed {
    char c;
    double d;
    int i[3];
};

// --- Struct and union definitions inside other declarations ---
typedef struct {
    int count;
    union {
        unsigned int wide;
        char narrow[4];
    } value;
} State;

struct Outer {
    struct Inner { short a, b; } inner;
    struct Inner more[2];
    long tail;
} g_outer;

typedef struct Node Node;           // Typedef of a struct defined later
struct Node {
    int val;
    Node *next;
};

struct Opaque;                      // Never defined: only pointers to it
struct Holder {
    struct Opaque *handle;
    struct NeverDeclared *other;
};

// --- Bit-field layout (only its size and the members around it are used) ---
struct Flags {
    int mode;
    int ready : 1;
    int level : 4;
    unsigned int : 0;               // Zero width: the next bit-field starts a new unit
    unsigned int kind : 3;
    char after;
};

struct Packed {
    char a;
    int b : 24;                     // Fits in the 3 bytes after `a`
    char c;
};

struct Spill {
    char a;
    int b : 30;                     // Does not fit after `a`: starts the next int
    long c : 40;
    short d;
};

union BitUnion {
    int x : 5;
    char y;
};

// --- Function types ---
typedef int binop_fn(int, int);
typedef long (*reader_fn)(void *cookie, char *buf, unsigned long n);

struct Ops {
    binop_fn *combine;
    reader_fn read;
    int (*compare)(const void *, const void *);
    void (*handlers[3])(int);
};

int apply(binop_fn *f, int a, int b);   // Prototype with a function-pointer parameter
int takes_array(char buf[20], int n);   // `char buf[20]` is `char *buf`
int takes_array(char *buf, int n) { return buf[0] + n; }
int unnamed(int, char *, double);

// --- Arrays with constant-expression sizes ---
char g_buf[sizeof(long) * 2 + sizeof(union Word)];
int g_matrix[3][sizeof(short) + 1];

#define MARK 0x5a

void clear(unsigned char *raw, int n) {
    for (int i = 0; i < n; i++) raw[i] = 0;
}

int find_mark(unsigned char *raw, int n) {
    for (int i = 0; i < n; i++) {
        if (raw[i] == MARK) return i;
    }
    return -1;
}

int sum(int n, ...) {
    va_list ap;
    va_start(ap, n);
    int total = 0, i;
    for (i = 0; i < n; i++) total += va_arg(ap, int);
    va_end(ap);
    return total;
}

int main(void) {
    // Locals, several per declaration
    int a = 3, b = a * 2, arr[4];
    const int *pa = &a;   // Shared borrow: `a` stays readable
    unsigned char lo = 200, hi = 100;
    const char *name = "decl", *other = name;
    arr[0] = a + b;
    arr[3] = *pa;
    printf("locals: %d %d %d %d %d %s %s\n", a, b, arr[0], arr[3], lo + hi, name, other);

    for (int i = 0, j = 10; i < j; i += 3) {
        if (i + j == 13) printf("for: i=%d j=%d\n", i, j);
    }
    int k1 = 1, k2;
    k2 = k1 + 1;
    printf("k: %d %d\n", k1, k2);

    printf("globals: %d %d %d %d %d %d\n", g_a, g_b, g_p == 0, (int)sizeof(g_arr), g_later, g_twice);
    int first = bump();
    int second = bump();   // Arguments are evaluated in an unspecified order: call it apart
    printf("static: %d %d %g %g\n", first, second, s_rate, s_other);

    union Word w;
    w.u = 0x01020304;
    printf("union Word: size %d, bytes %d %d %d %d\n", (int)sizeof(w), w.bytes[0], w.bytes[1],
           w.bytes[2], w.bytes[3]);
    w.f = 1.0f;
    printf("1.0f bits: %x\n", w.u);
    union Mixed m;
    m.d = 2.5;
    printf("union Mixed: size %d\n", (int)sizeof(m));
    m.i[2] = 9;
    printf("m.i[2] = %d\n", m.i[2]);

    State st;
    st.count = 2;
    st.value.wide = 0x41424344;
    printf("State: size %d, narrow[0] %c, count %d\n", (int)sizeof(State), st.value.narrow[0], st.count);

    g_outer.inner.a = 1;
    g_outer.more[1].b = 4;
    g_outer.tail = 100;
    struct Inner in;
    in.a = 7;
    in.b = 8;
    printf("Outer: size %d, %d %d %ld, Inner %d %d\n", (int)sizeof(struct Outer), g_outer.inner.a,
           g_outer.more[1].b, g_outer.tail, in.a, in.b);

    Node n2, n1;
    n2.val = 2;
    n2.next = 0;
    n1.val = 1;
    n1.next = &n2;
    printf("Node: %d -> %d, Holder %d\n", n1.val, n1.next->val, (int)sizeof(struct Holder));

    // Member offsets, found by overlaying each struct with bytes (there is no
    // pointer subtraction or offsetof)
    union { struct Flags s; unsigned char raw[sizeof(struct Flags)]; } fl;
    clear(fl.raw, (int)sizeof(fl.raw));
    fl.s.mode = 3;
    fl.s.after = MARK;
    printf("Flags: size %d, mode %d, after at %d\n", (int)sizeof(struct Flags), fl.s.mode,
           find_mark(fl.raw, (int)sizeof(fl.raw)));
    union { struct Packed s; unsigned char raw[sizeof(struct Packed)]; } pk;
    clear(pk.raw, (int)sizeof(pk.raw));
    pk.s.c = MARK;
    printf("Packed: size %d, c at %d\n", (int)sizeof(struct Packed), find_mark(pk.raw, (int)sizeof(pk.raw)));
    union { struct Spill s; unsigned char raw[sizeof(struct Spill)]; } sp;
    clear(sp.raw, (int)sizeof(sp.raw));
    sp.s.d = MARK;
    printf("Spill: size %d, d at %d\n", (int)sizeof(struct Spill), find_mark(sp.raw, (int)sizeof(sp.raw)));
    printf("BitUnion: size %d\n", (int)sizeof(union BitUnion));

    struct Ops ops;
    ops.combine = 0;
    ops.read = 0;
    printf("Ops: size %d, null %d\n", (int)sizeof(struct Ops), ops.combine == 0 && ops.read == 0);
    int (*cmp)(const void *, const void *) = 0;
    char (*row)[4] = 0;
    printf("pointers: %d %d %d\n", cmp == 0, row == 0, (int)sizeof(*row));

    printf("arrays: %d %d\n", (int)sizeof(g_buf), (int)sizeof(g_matrix));
    char small[8];
    small[0] = 'A';
    printf("takes_array: %d\n", takes_array(small, 1));
    printf("sum: %d\n", sum(4, 1, 2, 3, 4));

    char out[32];
    sprintf(out, "%d-%d", 4, 2);
    say(out);
    printf("strlen: %lu\n", strlen(out));

    __extension__ long long big = 1LL << 40;
    register int r = 2;
    volatile int v = 3;
    int const ci = 4;
    printf("qualifiers: %lld %d %d %d\n", big, r, v, ci);
    return g_twice + s_count;
}

int g_later = 11;
