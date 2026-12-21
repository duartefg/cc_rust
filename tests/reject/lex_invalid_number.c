// expect-error: invalid suffix `abc` on integer constant
int main(void) {
    int x = 12abc;
    return x;
}
