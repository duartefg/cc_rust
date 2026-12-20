// expect-error: cannot cast `int*` to `int`
int main() {
    int x = 1;
    int addr = (int)&x;
    return addr;
}
