// Recursion, switch fallthrough, break/continue, short-circuit, and a state machine.
int printf(const char *fmt, ...);

int ackermann(int m, int n) {
    if (m == 0) return n + 1;
    if (n == 0) return ackermann(m - 1, 1);
    return ackermann(m - 1, ackermann(m, n - 1));
}

int collatz_steps(int n) {
    int steps = 0;
    while (n != 1) {
        if (n % 2 == 0) {
            n = n / 2;
        } else {
            n = 3 * n + 1;
        }
        steps++;
    }
    return steps;
}

int classify(int c) {
    int score = 0;
    switch (c % 5) {
        case 0:
            score += 1;
        case 1:
            score += 10;
            break;
        case 2:
            score += 100;
            break;
        default:
            score += 1000;
    }
    return score;
}

int main() {
    printf("ackermann(2,3)=%d ackermann(3,3)=%d\n", ackermann(2, 3), ackermann(3, 3));
    int best = 0;
    int best_n = 0;
    for (int n = 1; n < 1000; n++) {
        int s = collatz_steps(n);
        if (s > best) {
            best = s;
            best_n = n;
        }
    }
    printf("longest collatz below 1000: n=%d steps=%d\n", best_n, best);

    int total = 0;
    for (int c = 0; c < 12; c++) total += classify(c);
    printf("classify total=%d\n", total);

    int primes = 0;
    for (int n = 2; n < 200; n++) {
        int is_prime = 1;
        for (int d = 2; d * d <= n; d++) {
            if (n % d == 0) {
                is_prime = 0;
                break;
            }
        }
        if (!is_prime) continue;
        primes++;
    }
    printf("primes below 200: %d\n", primes);

    // State machine over a string: count numbers
    const char *s = "ab12cd345e6789f";
    int state = 0;
    int numbers = 0;
    for (int i = 0; s[i] != 0; i++) {
        int digit = s[i] >= '0' && s[i] <= '9';
        switch (state) {
            case 0:
                if (digit) {
                    state = 1;
                    numbers++;
                }
                break;
            case 1:
                if (!digit) state = 0;
                break;
        }
    }
    printf("numbers in string: %d\n", numbers);
    return primes;
}
