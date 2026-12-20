// E0308: a non-void function can reach its end without returning a value.
int sign(int x) {
    if (x > 0) {
        return 1;
    } else if (x < 0) {
        return -1;
    }
}

// OK: every path returns, and `while (1)` only exits via `return`.
int first_even(int start) {
    while (1) {
        if (start % 2 == 0) return start;
        start++;
    }
}

int main(void) {
    return sign(3) + first_even(3);
}
