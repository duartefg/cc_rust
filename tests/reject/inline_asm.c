// expect-error: unsupported constraint "x" in `__asm__`
// expect-error: unsupported constraint "r" in `__asm__`
// expect-error: cannot use this `%` in `__asm__` text: there is no operand with that number
// expect-error: unknown register `rzz` in `__asm__` clobbers
// expect-error: `__asm__` cannot change %rsp or %rbp
// expect-error: an `__asm__` output cannot be `const`
// expect-error: the `__asm__` operand must be a constant
// expect-error: this `__asm__` operand's register is already used by another operand or a clobber
// expect-error: cannot use this `%` in `__asm__` text: `%h` needs an operand in `a`, `b`, `c` or `d`
// expect-error: unsupported constraint "r" in `__asm__`
int main(void) {
    double d = 1.0;
    int a = 1, b = 2;
    const int k = 3;
    __asm__("" : : "x" (d));                    // SSE registers are not supported
    __asm__("" : "r" (a));                      // An output needs `=` or `+`
    __asm__("movl %3, %0" : "=r" (a) : "r" (b));
    __asm__("" : : : "rzz");
    __asm__("" : : : "rsp");
    __asm__("" : "=r" (k));
    __asm__("" : : "i" (b));
    __asm__("" : "=a" (a), "=a" (b));
    __asm__("movb %h0, %h0" : "+r" (a));
    __asm__("" : : "r" (d));                    // A double is not an integer
    return a + b;
}
