// expect-error: `section` needs a name of letters, digits, `_`, `.`, `-` and `$`
// expect-error: `alias` takes a string literal
// expect-error: `section` in a function is only supported on a `static` variable
// expect-error: `alias` is only supported at file scope
// `section` and `alias` written wrongly: a name the assembler would not read, an argument
// that is not a string, and in a function, on a variable on the stack or as an alias
int spaced __attribute__((section("my section")));
void named(void) __attribute__((alias(named_too)));

int main(void) {
    int local __attribute__((section("locals"))) = 1;
    extern int other __attribute__((alias("spaced")));
    return local;
}
