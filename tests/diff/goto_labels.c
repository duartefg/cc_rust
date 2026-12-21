// `goto` in every direction, and `&&`/`||` as values.
#include <stdio.h>
#include <string.h>

static int sum_to(int n) {
    int i = 0, total = 0;
again:
    if (i > n) goto done;
    total += i++;
    goto again;
done:
    return total;
}

static int find(int m[3][3], int x) {
    int r, c;
    for (r = 0; r < 3; r++)
        for (c = 0; c < 3; c++)
            if (m[r][c] == x) goto found;
    return -1;
found:
    return r * 10 + c;
}

static int into_blocks(int k) {          // Into a loop and an `if`, and past dead code
    int n = 0;
    if (k == 1) goto inside;
    if (k == 2) goto branch;
    while (n < 3) {
        n += 1;
inside:
        n += 10;
    }
    return n;
    if (n) {
        int dead = 5;
branch:
        dead = 7;
        n += dead;
    }
    return n * 2;
}

static const char *classify(int c) {
    switch (c) {
        case 'a': goto vowel;
        case 'b': break;
        case 'e':
        vowel: return "vowel";
        default: other: if (c == '?') goto end;
            return "other";
    }
    if (c == 'z') goto other;
    return "consonant";
end: {}
    return "mark";
}

static int state(const char *s) {
    int words = 0;
space:
    if (!*s) goto stop;
    if (*s++ == ' ') goto space;
    words++;
word:
    if (!*s) goto stop;
    if (*s++ == ' ') goto space;
    goto word;
stop:
    return words;
}

static int skips(int c) {
    if (c) goto over;
    int x = 1;
    x++;
    printf("x %d\n", x);
over:
    x = 4;
    { int over = 3; x += over; }         // Labels have names of their own
    do { if (c > 1) goto next; x++; next: c--; } while (c > 0);
    return x;
}

int main(void) {
    int m[3][3] = { { 1, 2, 3 }, { 4, 5, 6 }, { 7, 8, 9 } };
    printf("%d %d %d\n", sum_to(10), find(m, 6), find(m, 42));
    printf("%d %d %d\n", into_blocks(0), into_blocks(1), into_blocks(2));
    printf("%s %s %s %s %s\n", classify('a'), classify('b'), classify('e'), classify('x'), classify('?'));
    printf("%d %d\n", state("  the quick  brown fox "), state(""));
    printf("%d %d %d\n", skips(0), skips(1), skips(3));
    const char *p = "-x";
    int k = 0, a = p && p[0] == '-' && p[1] == 'x', b = !(p && k++ && k++) || k++;
    printf("%d %d %d %d\n", a, b, k, (k || p) + (k > 0 && 0.5) * 2);
    return 0;
}
