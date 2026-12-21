// expect-error: cannot find value `INNER` in this scope
int main(void) {
    { enum { INNER = 1 }; }
    return INNER;
}
