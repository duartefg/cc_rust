// expect-error: a typedef cannot have an initializer
// expect-error: expected `;` after expression
int main(void) {
    typedef int Count = 3;
    {
        typedef long Inner;
    }
    Inner gone = 1;     // Out of its block, `Inner` is no type
    return 0;
}
