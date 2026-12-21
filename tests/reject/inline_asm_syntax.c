// expect-error: `asm goto` is not supported
int main(void) {
    __asm__ goto("jmp %l0" : : : : done);
done:
    return 0;
}
