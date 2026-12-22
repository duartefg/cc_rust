// expect-exit: 0
// A function pointer converts to `void *` without a cast, as gcc and clang allow and POSIX's
// `dlsym` needs: tinyexpr keeps its functions in a table of `const void *address`, passes them
// as `const void *`, and compares them with `==`. Calling one takes a cast back. The address
// of a function is not heap memory, so nothing frees it.

static double twice(double x) { return 2 * x; }
static double add(double a, double b) { return a + b; }

struct Entry { const char *name; const void *address; int arity; };
static const struct Entry functions[] = { {"twice", twice, 1}, {"add", add, 2}, {0, 0, 0} };

static const void *kept;
static void keep(const void *function) { kept = function; }

static double call(const struct Entry *e, double a, double b) {
    if (e->arity == 1) return ((double (*)(double))e->address)(a);
    return ((double (*)(double, double))e->address)(a, b);
}

int main(void) {
    void *local = twice;
    keep(add);
    double r = call(&functions[0], 3, 0) + call(&functions[1], 1, 2);
    int same = local == twice && kept == add && functions[1].address != twice;
    return r == 9 && same ? 0 : 1;
}
