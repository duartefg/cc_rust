// expect-exit: 57
// `do ... while (0)` runs once, `while (1)` only ends at a `break`, and `++p` and `p++`
// leave `p` in charge of its memory.
void *malloc(unsigned long size);
void free(void *p);
#define RELEASE(p) do { free(p); (p) = 0; } while (0)

int last_digit(const char *s) {
    int digit = 0;
    for (const char *p = s; *p; ++p) digit = *p - '0';
    return digit;
}

int skip(char *s) {
    char *next = ++s;
    return next == s ? *s : 0;
}

int main(void) {
    int total = 0;
    char *p = malloc(4);
    if (!p) return 1;
    p[0] = '4'; p[1] = '7'; p[2] = 0;
    total += last_digit(p);
    RELEASE(p);
    char pair[2];
    pair[1] = 20;
    total += skip(pair);

    int n = 0;
    do {
        char *each = malloc(8);    // Freed at the end of each round
        if (!each) continue;
        *each = 10;
        total += *each;
    } while (++n < 2);

    char *found;
    while (1) {
        found = malloc(1);
        if (found) break;
    }
    *found = 10;
    total += *found;               // Set on the only way out

    char *late;
    if (late = malloc(1), late) {
        *late = 0;
        total += *late;
    }
    static char *cache;
    char *mine = cache;
    if (!mine) mine = malloc(1);
    if (mine) *mine = 0;
    cache = mine;                  // A `static` keeps it
    return total;
}
