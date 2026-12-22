// `section("name")` puts a function or variable in that section, and `alias("target")` makes
// a symbol another name for a definition in the same file. A registry gathers entries in a
// section, which the linker brackets with `__start_` and `__stop_` symbols.
#include <stdio.h>
#include <string.h>

struct command {
    const char *name;
    int (*run)(int);
};

static int twice(int n) { return 2 * n; }
static int square(int n) { return n * n; }

#define REGISTER(var, n, f) \
    static const struct command var __attribute__((used, section("commands"), aligned(16))) = { n, f }

REGISTER(cmd_twice, "twice", twice);
REGISTER(cmd_square, "square", square);

extern const struct command __start_commands[], __stop_commands[];

// Code in its own section, with a jump table and strings that go elsewhere and back
__attribute__((section(".text.cold_paths"))) const char *describe(int code) {
    switch (code) {
        case 0: return "zero";
        case 1: return "one";
        case 2: return "two";
        case 3: return "three";
        case 4: return "four";
        case 5: return "five";
        default: return "many";
    }
}

const int limits[3] __attribute__((section(".rodata.limits"))) = { 10, 20, 30 };
int counters[4] __attribute__((section(".bss.counters")));
const char *greeting __attribute__((section(".data.greeting"))) = "hello";

static int next_id(void) {
    static int id __attribute__((section(".data.ids"))) = 100;
    return id++;
}

int add(int a, int b) { return a + b; }
int sum(int a, int b) __attribute__((alias("add")));
extern __typeof__(add) plus __attribute__((weak, alias("sum")));   // An alias of an alias
static int sub(int a, int b) { return a - b; }
static int minus(int a, int b) __attribute__((alias("sub")));

int total = 7;
extern int grand_total __attribute__((alias("total")));

int main(void) {
    int found = 0;
    for (const struct command *c = __start_commands; c < __stop_commands; c++) {
        if (strcmp(c->name, "twice") == 0) found += c->run(5);
        if (strcmp(c->name, "square") == 0) found += c->run(5);
    }
    printf("%d commands, sum %d\n", (int)(__stop_commands - __start_commands), found);
    printf("%s %s %s\n", describe(2), describe(5), describe(9));
    counters[1] = limits[2];
    printf("%d %d %s\n", counters[1], counters[0], greeting);
    int a = next_id();
    int b = next_id();
    printf("%d %d\n", a, b);
    printf("%d %d %d\n", sum(2, 3), plus(4, 5), minus(9, 4));
    grand_total += 3;
    printf("%d %d %d\n", total, grand_total, &total == &grand_total);
    printf("%d\n", sum == add);
    return 0;
}
