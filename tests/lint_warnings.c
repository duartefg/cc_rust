// rustc-style lints that warn but still compile:
// unused_variables, unused_assignments, unreachable_code, dead_code.
int printf(const char *fmt, int a);

int helper(int x) {          // dead_code: never called from `main`
    return x * 2;
}

int clamp(int v) {
    int unused = 7;          // unused_variables
    int _ignored = 1;        // `_` prefix opts out, as in Rust
    int scratch;
    scratch = 3;             // assigned to, but never used
    int r = 0;               // unused_assignments: overwritten before read
    r = v;
    if (r > 10) {
        return 10;
    }
    return r;
    printf("never runs %d\n", r);  // unreachable_code
}

int main(void) {
    printf("clamped=%d\n", clamp(42));
    return 0;
}
