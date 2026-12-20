// Deny-by-default lints caught at compile time, like rustc.
int main(void) {
    int big = 3000000000;          // overflowing_literals
    int ok = -2147483648;          // in range
    int sum = 2147483647 + 1;      // arithmetic_overflow
    int q = ok / 0;                // unconditional_panic: divide by zero
    int arr[3];
    arr[0] = 1;
    arr[5] = 2;                    // unconditional_panic: index out of bounds
    int s = 1 << 40;               // arithmetic_overflow: shift
    return big + sum + q + arr[0] + s;
}
