// Macro expansion results, compared token for token with `gcc -E -P` by tests/pp.sh
// (whitespace is ignored). Not compiled: the output only needs to be tokens.

// C11 6.10.3.5 EXAMPLE 3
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
#define str(x) # x
example3_1: f(y+1) + f(f(z)) % t(t(g)(0) + t)(1);
example3_2: g(x+(3,4)-w) | h 5) & m
        (f)^m(m);
example3_3: p() i[q()] = { q(1), r(2,3), r(4,), r(,5), r(,) };
example3_4: char c[2][6] = { str(hello), str() };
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

// EXAMPLE 4
#define xstr(s) str(s)
#define debug(s, t) printf("x" # s "= %d, x" # t "= %s", \
                           x ## s, x ## t)
#define INCFILE(n) vers ## n
#define glue(a, b) a ## b
#define xglue(a, b) glue(a, b)
#define HIGHLOW "hello"
#define LOW LOW ", world"
example4_1: debug(1, 2);
example4_2: fputs(str(strncmp("abc\0d", "abc", '\4') // this goes away
        == 0) str(: @\n), s);
example4_3: xstr(INCFILE(2).h)
example4_4: glue(HIGH, LOW);
example4_5: xglue(HIGH, LOW)

// EXAMPLE 5
#define t(x,y,z) x ## y ## z
example5: int j[] = { t(1,2,3), t(,4,5), t(6,,7), t(8,9,),
        t(10,,), t(,11,), t(,,12), t(,,) };
#undef t

// EXAMPLE 7
#define debug2(...) fprintf(stderr, __VA_ARGS__)
#define showlist(...) puts(#__VA_ARGS__)
#define report(test, ...) ((test)?puts(#test):\
        printf(__VA_ARGS__))
example7_1: debug2("Flag");
example7_2: debug2("X = %d\n", x);
example7_3: showlist(The first, second, and third items.);
example7_4: report(x>y, "x is %d but y is %d", x, y);

// 6.10.3.4p4: unspecified, and gcc gives `2*9*g`
#define f1(a) a*g1
#define g1(a) f1(a)
rescan_1: f1(2)(9)

// Mutual recursion stops at the name already being expanded
#define AA BB
#define BB AA
#define self self + 1
mutual: AA BB self

// A function-like name without `(` is left alone, even across a macro that is empty
#define EMPTY
#define call(v) [v]
#define LP (
no_call_1: call EMPTY (1) call
no_call_2: call LP 2)
no_call_3: call
  (3)

// Arguments: empty ones, parentheses protecting commas, comments, newlines
#define one(a) <a>
#define two(a, b) <a|b>
#define three(a, b, c) <a|b|c>
args_1: one() two(,) three(,,) one(( a, b )) two((1,2), [3])
args_2: two(/* comment */ x /* another */, y // line comment
        )
args_3: one(
        spread
        over
        lines)

// Arguments are expanded first, except next to `#` and `##`
#define ONE 1
#define cat(a, b) a ## b
#define xcat(a, b) cat(a, b)
#define both(a) a #a cat(a, _x)
pre_1: cat(ONE, ONE) xcat(ONE, ONE) both(ONE)
pre_2: cat(O, NE) cat(,) cat(a,) cat(,b)

// Stringizing: spacing is normalized, quotes and backslashes in literals escaped
stringize_1: str(  a   +   b  ) str(a+b) str( "q\"uote" '\'' '"' )
stringize_2: str(/* c */ x /* c */ y) str() xstr(str(nested))

// Variadic
#define va(fmt, ...) fmt: __VA_ARGS__
#define gnu_comma(fmt, ...) f(fmt, ## __VA_ARGS__)
#define named(args...) <args>
#define count(...) count_(__VA_ARGS__, 3, 2, 1, 0)
#define count_(a, b, c, n, ...) n
variadic_1: va(a) va(a, b) va(a, b, c) va(a,)
variadic_2: gnu_comma(a) gnu_comma(a, b) gnu_comma(a, b, c)
variadic_3: named(x, y) count(a) count(a, b) count(a, b, c)

// Object-like macros whose body pastes or contains `#`
#define OBJ_PASTE x ## y
#define OBJ_HASH # define
objects: OBJ_PASTE OBJ_HASH

// Expansions forming a macro call with arguments from the source
#define fn_name call
#define fn_id(v) v
forming_1: fn_name(5) fn_id(call)(6) fn_id(fn_id)(fn_id)(7)

// Conditionals
#define LEVEL 3
#define DEF_TEST defined(LEVEL) && defined LEVEL && !defined(NOPE)
#if LEVEL * 2 == 6 && DEF_TEST
cond_1: yes
#else
cond_1: no
#endif
#if 0
  #if garbage ( (
    'unterminated quote
    #error not reached
  #endif
#elif 1
cond_2: elif
#endif
#ifndef LEVEL
cond_3: wrong
#elif LEVEL == 3
cond_3: right
#endif
#if (-1 < 0u) || (0x8000000000000000 > 0) != 1
cond_4: unsigned
#endif
#if 10 / 3 == 3 && 10 % 3 == 1 && (1 ? 2 : (1 / 0)) == 2 && ('A' + 1 == 'B')
cond_5: arithmetic
#endif

// Redefining identically is allowed; #undef then define anew
#define SAME (1 + 2)
#define SAME (1 + 2)
#undef SAME
#define SAME other
redefine: SAME
