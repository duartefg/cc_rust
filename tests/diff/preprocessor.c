// The preprocessor against gcc's: macro expansion (the examples of C11 6.10.3.5),
// `#` and `##`, variadic macros, `#if` arithmetic and the predefined macros. Most
// results are turned into strings with `xstr` and printed, so any difference in the
// expansion shows up in the output.
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <stddef.h>

#define str(...) # __VA_ARGS__
#define xstr(...) str(__VA_ARGS__)

// --- C11 6.10.3.5 EXAMPLE 3: rescanning and the hideset rules ---
#define x 3
#define f(a) f(x * (a))
#undef x
#define x 2
#define g f
#define z z[0]
#define h g(~
#define m(a) a(w)
#define w 0,1
#define t(a) a
#define p() int
#define q(x) x
#define r(x,y) x ## y

static void example3(void) {
    puts(xstr(f(y+1) + f(f(z)) % t(t(g)(0) + t)(1);));
    puts(xstr(p() i[q()] = { q(1), r(2,3), r(4,), r(,5), r(,) };));
}

#undef f
#undef g
#undef h
#undef m
#undef p
#undef q
#undef r
#undef t
#undef w
#undef x
#undef z

// --- EXAMPLE 4: `#` and `##` ---
#define debug(s, t) printf("x" # s "= %d, x" # t "= %s\n", \
                           x ## s, x ## t)
#define INCFILE(n) vers ## n
#define glue(a, b) a ## b
#define xglue(a, b) glue(a, b)
#define HIGHLOW "hello"
#define LOW LOW ", world"

static void example4(void) {
    int x1 = 7;
    const char *x2 = "two";
    debug(1, 2);
    puts(str(strncmp("abc\0d", "abc", '\4') // this goes away
             == 0) str(: \n));
    puts(xstr(INCFILE(2).h));
    puts(glue(HIGH, LOW));
    puts(xglue(HIGH, LOW));
}

// --- EXAMPLE 5: placemarkers ---
#define t3(x,y,z) x ## y ## z

static void example5(void) {
    puts(xstr({ t3(1,2,3), t3(,4,5), t3(6,,7), t3(8,9,),
                t3(10,,), t3(,11,), t3(,,12), t3(,,) }));
    int sum = t3(1,2,3) + t3(,4,5) + t3(6,,7) + t3(8,9,) + t3(10,,) + t3(,11,) + t3(,,12);
    printf("placemarker sum %d\n", sum);
}

// --- EXAMPLE 7: variable arguments ---
#define showlist(...) puts(#__VA_ARGS__)
#define report(test, ...) if (test) puts(#test); else printf(__VA_ARGS__)
#define log_line(fmt, ...) printf("[log] " fmt "\n", ## __VA_ARGS__)
#define count_args(...) count_impl(__VA_ARGS__, 5, 4, 3, 2, 1, 0)
#define count_impl(a, b, c, d, e, n, ...) n

static void example7(void) {
    int x = 3, y = 4;
    showlist(The first, second, and third items.);
    report(x>y, "x is %d but y is %d\n", x, y);
    report(x<y, "x is %d but y is %d\n", x, y);
    log_line("plain");
    log_line("with %d and %s", 42, "args");
    printf("count %d %d %d\n", count_args(a), count_args(a, b, c), count_args(a, b, c, d, e));
}

// --- Rescanning corner cases ---
#define EMPTY
#define LPAREN (
#define call(x) [x]
static int self = 10, ping = 20, pong = 30;
#define self self + 1
#define ping pong
#define pong ping
#define twice(x) x x
#define apply(fn, v) fn(v)
#define neg(v) (-(v))
#define id(v) v
#define cat3(a, b, c) a ## b ## c
#define xcat3(a, b, c) cat3(a, b, c)

static int value(void) { return 5; }
#define value() (value() * 2)

static void rescanning(void) {
    puts(xstr(call EMPTY (1)));
    puts(xstr(call LPAREN 2)));
    puts(xstr(twice(call(3))));
    puts(xstr(id(id)(4)));
    printf("self %d ping %d pong %d\n", self, ping, pong);
    printf("apply %d nested %d\n", apply(neg, 5), id(id(id(6))));
    printf("function and macro %d\n", value());
    printf("pasted %d\n", xcat3(1, 2, 3) + cat3(0x, f, f));
    int ab = 9;
    printf("pasted name %d\n", cat3(a, , b));
    puts(xstr(str(  spaced   out  ) str(a+b) str("q\"uote" '\'')));
}

// --- #if arithmetic ---
#if -1 > 0u
#define UNSIGNED_COMPARE "yes"
#else
#define UNSIGNED_COMPARE "no"
#endif

#if 1 || (1 / 0)
#define SHORT_CIRCUIT "skipped"
#endif

#if 0 && (1 / 0)
#elif (3 ? 0 : 1 / 0) == 0 && (0 ? 1 / 0 : 4) == 4
#define TERNARY "ok"
#endif

#if 'a' == 97 && '\n' == 10 && '\377' < 0 && '\x41' == 65
#define CHARS "ok"
#endif

#if (0x7fffffffffffffff + 0 > 0) && (0xffffffffffffffff == -1) && (1 << 62) > 0
#define WIDE "ok"
#endif

#if defined UNSIGNED_COMPARE && defined(SHORT_CIRCUIT) && !defined NOT_DEFINED && NOT_DEFINED == 0
#define DEFINED "ok"
#endif

#define LEVEL 3
#if LEVEL > 5
#define LEVEL_NAME "high"
#elif LEVEL > 2
#  if LEVEL == 3
#    define LEVEL_NAME "three"
#  else
#    define LEVEL_NAME "mid"
#  endif
#else
#define LEVEL_NAME "low"
#endif

#ifdef NOT_DEFINED
#error "this branch is skipped, so this is never reported; nor is a stray ' quote
#endif

#if __has_include(<stdio.h>) && !__has_include("no/such/header.h")
#define HAS_INCLUDE "ok"
#endif

#if (-7 / 2) == -3 && (-7 % 2) == -1 && (~0 == -1) && (-1 >> 1) == -1 && (3 ^ 5) == 6
#define SIGNED_ARITH "ok"
#endif

static void conditionals(void) {
    printf("%s %s %s %s %s %s %s %s %s\n", UNSIGNED_COMPARE, SHORT_CIRCUIT, TERNARY, CHARS, WIDE,
           DEFINED, LEVEL_NAME, HAS_INCLUDE, SIGNED_ARITH);
}

// --- Predefined macros and standard headers ---
static void predefined(void) {
    printf("stdc %d version %ld hosted %d\n", __STDC__, (long)__STDC_VERSION__, __STDC_HOSTED__);
    printf("line %d\n", __LINE__);
#line 500
    printf("line after #line %d\n", __LINE__);
    const char *file = __FILE__;
    const char *slash = strrchr(file, '/');
    if (slash) file = slash + 1;
    printf("file ends with %s\n", file);
    printf("x86_64 %d lp64 %d char_bit %d\n", __x86_64__, __LP64__, __CHAR_BIT__);
    printf("limits %d %d %ld %lu\n", INT_MAX, SCHAR_MIN, LONG_MAX, ULONG_MAX);
    printf("sizes %zu %zu\n", sizeof(size_t), sizeof(ptrdiff_t));
    printf("null %d\n", NULL == (void *)0);
}

int main(void) {
    example3();
    example4();
    example5();
    example7();
    rescanning();
    conditionals();
    predefined();
    return 0;
}
