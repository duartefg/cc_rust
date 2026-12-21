// expect-error: parameter 2 of `add` needs a name
int add(int a, int) {
    return a;
}

int main(void) {
    return add(1, 2);
}
