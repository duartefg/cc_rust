// expect-error: function `helper` can only be called: function pointers are not supported yet
int helper(int x) { return x; }

int main(void) {
    int (*fp)(int) = helper;
    return 0;
}
