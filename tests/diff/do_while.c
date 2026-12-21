// `do ... while`: the body runs before the first test.
#include <stdio.h>
#include <stdlib.h>

#define SWAP(a, b) do { int swap_tmp = (a); (a) = (b); (b) = swap_tmp; } while (0)
#define FREE(p) do { free(p); (p) = NULL; } while (0)
enum { NEVER = 0 };

int digits(unsigned n) {
    int count = 0;
    do count++; while (n /= 10);
    return count;
}

int find(const int *a, int n, int want) {
    int i = 0;
    do {
        if (a[i] == want) return i;
    } while (++i < n);
    return -1;
}

int first_set(int n) {
    do {
        if (n & 1) break;
        return n;
    } while (1);
    return -n;
}

int main(void) {
    int i = 10;
    do { printf("%d ", i); i++; } while (i < 5);
    printf("\n");
    i = 0;
    do {
        i++;
        if (i == 2) continue;    // Goes to the test, not to the top
        if (i == 6) break;
        printf("%d ", i);
    } while (i < 8);
    printf("| %d\n", i);
    int once = 0;
    do { once++; if (once < 10) continue; once = 100; } while (0);
    printf("%d\n", once);

    int x = 1, y = 2;
    if (x) SWAP(x, y); else x = 9;
    printf("%d %d\n", x, y);
    printf("%d %d %d\n", digits(0), digits(7), digits(123456));
    int a[4] = { 4, 8, 15, 16 };
    printf("%d %d %d\n", find(a, 4, 15), find(a, 4, 4), find(a, 4, 5));
    printf("%d %d\n", first_set(3), first_set(4));

    // Nested, with the loops' own `break` and `continue`, and a `switch` inside
    int total = 0;
    i = 0;
    do {
        int j = 0;
        do {
            switch (j) {
                case 1: continue;
                case 3: break;
                default: total += i * 10 + j;
            }
            if (j == 4) break;
        } while (++j < 6);
        while (j-- > 0) total++;
    } while (++i < 3);
    printf("%d\n", total);

    char *p = malloc(8);
    if (!p) return 1;
    p[0] = 'z';
    printf("%c\n", p[0]);
    FREE(p);
    printf("%d\n", p == NULL);
    int n = 0;
    do {
        char *each = malloc(16);
        if (!each) return 1;
        each[0] = (char)('a' + n);
        printf("%c", each[0]);
        free(each);
    } while (n++, n < 5);
    printf("\n");
    do ; while (NEVER);
    int chosen;                  // Set on the only way out of the loop
    while (1) { chosen = 5; if (chosen) break; }
    printf("%d\n", chosen);
    return 0;
}
