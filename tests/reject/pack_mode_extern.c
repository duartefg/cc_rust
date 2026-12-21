// expect-error: this `mode` needs an integer type, not `char*`
// expect-error: this `mode` needs a floating type, not `int`
// expect-error: an `extern` declaration in a block cannot have an initializer
// expect-error: conflicting types for `count`: declared as `int`, now `long`
// expect-error: `count2` is declared at file scope as something else
typedef char *ptr __attribute__((mode(DI)));
typedef int fl __attribute__((mode(SF)));
int count;
int count2(void);
int main(void) {
    extern int other = 1;
    extern long count;
    extern int count2;
    return other;
}
