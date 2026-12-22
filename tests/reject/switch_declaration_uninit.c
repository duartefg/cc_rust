// expect-error: use of possibly-uninitialized variable `total`
// A variable declared before the first label of a `switch` has no value in the arms until
// one sets it
int counted(int n) {
    switch (n) {
        int total;
    case 0:
        total = 5;
        return total;
    case 1:
        return total;
    }
    return 0;
}

int main(void) {
    return counted(0);
}
