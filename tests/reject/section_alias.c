// expect-error: the alias target `nothing` of `missing` is not a function in this file
// expect-error: `undefined` is an alias of `only_declared`, which is not defined in this file
// expect-error: `wrong_type` has type `long (int, int)`, and its alias target `add` type `int (int, int)`
// expect-error: `defined_too` cannot have both a body and `alias`
// expect-error: `loop_a` is an alias of itself, through other aliases
// expect-error: `loop_b` is an alias of itself, through other aliases
// expect-error: the alias target `count_after` of `later` must be a variable declared before it
// expect-error: `narrow` has type `int`, and its alias target `count` type `long`
// expect-error: `with_value` is an alias, so it cannot be defined
// expect-error: `plain` must be an alias in its first declaration
// expect-error: `moved` was given section `one` before, and `two` here
// expect-error: `section` is not supported on a thread-local variable
// expect-error: `outside` is an alias of `elsewhere`, which is not defined in this file
// expect-error: `in_mixed` is writable data, and cannot share section `mixed` with `shared`, which is code
// expect-error: `filled` has a value, so it cannot go in zero-filled section `.bss.filled`
// `section` and `alias` used wrongly: an alias needs a target defined in this file, with its
// type, and no definition of its own; a section holds one kind of thing
int add(int a, int b) { return a + b; }
void only_declared(void);
long count = 1;
extern int elsewhere;

void missing(void) __attribute__((alias("nothing")));
void undefined(void) __attribute__((alias("only_declared")));
long wrong_type(int a, int b) __attribute__((alias("add")));
int defined_too(int a, int b) __attribute__((alias("add")));
int defined_too(int a, int b) { return a; }
void loop_a(void) __attribute__((alias("loop_b")));
void loop_b(void) __attribute__((alias("loop_a")));

extern long later __attribute__((alias("count_after")));
long count_after = 2;
extern int narrow __attribute__((alias("count")));
long with_value __attribute__((alias("count"))) = 3;
long plain;
extern long plain __attribute__((alias("count")));
extern int outside __attribute__((alias("elsewhere")));

int shared(void) __attribute__((section("mixed")));
int shared(void) { return 1; }
int in_mixed __attribute__((section("mixed"))) = 1;
int filled __attribute__((section(".bss.filled"))) = 5;
int moved __attribute__((section("one")));
extern int moved __attribute__((section("two")));
__thread int per_thread __attribute__((section("tls")));

int main(void) {
    return add(1, 2);
}
