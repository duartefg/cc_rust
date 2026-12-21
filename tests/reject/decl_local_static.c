// expect-error: `static` declarations inside functions are not supported yet
int counter(void) {
    static int calls = 0;
    calls += 1;
    return calls;
}

int main(void) {
    return counter();
}
