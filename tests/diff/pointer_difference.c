// `p - q` counts elements, and `<`, `<=`, `>`, `>=` order pointers into one array.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct Odd { char name[5]; short n; char tail[4]; };   // 12 bytes
int numbers[10] = { 5, 3, 8, 1, 9, 2, 7, 4, 6, 0 };
struct Odd odds[4];
ptrdiff_t fixed = &numbers[7] - numbers;               // Known at compile time
static long backwards = numbers - &numbers[3];
int half[&numbers[8] - &numbers[4]];
char text[] = "key=value=more";

size_t length(const char *s) {
    const char *end = s;
    while (*end) ++end;
    return end - s;
}

void reverse(char *lo, char *hi) {
    while (lo < --hi) { char t = *lo; *lo++ = *hi; *hi = t; }
}

long sum(const int *p, const int *end) {
    long total = 0;
    for (; p != end; p++) total += *p;
    return total;
}

const int *search(const int *lo, const int *hi, int want) {
    while (lo < hi) {
        const int *mid = lo + (hi - lo) / 2;
        if (*mid == want) return mid;
        if (*mid < want) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

int main(void) {
    printf("%td %ld %zu\n", fixed, backwards, sizeof half / sizeof *half);
    printf("%zu %zu\n", length("hello"), length(""));
    char *eq = strchr(text, '=');
    if (!eq) return 1;
    printf("%.*s at %d\n", (int)(eq - text), text, (int)(eq - text));
    reverse(text, text + strlen(text));
    printf("%s\n", text);
    printf("%ld %ld\n", sum(numbers, numbers + 10), sum(&numbers[2], &numbers[5]));

    struct Odd *a = &odds[3], *b = odds;
    printf("%ld %ld %ld\n", (long)(a - b), (long)(b - a), (long)(&a->tail[2] - a->tail));
    printf("%d\n", (int)((char *)a - (char *)b));
    printf("%d %d %d %d\n", a < b, a > b, b <= odds, b >= odds + 1);
    double grid[3][4];
    printf("%d %d\n", (int)(&grid[2][1] - &grid[2][0]), (int)(grid[2] - grid[0]));
    printf("%d\n", (int)(&grid[2] - grid));
    void *v = &numbers[4];
    int *n4 = &numbers[4];
    printf("%d %d\n", v < (void *)&numbers[5], v >= (void *)n4);
    const int *c = numbers + 6;
    int *m = numbers + 2;
    printf("%d %d %d\n", (int)(c - m), (int)(m - c), m < c);
    printf("%d %d\n", (int)sizeof(m - m), (c - m) / -3 < 0);
    unsigned char bytes[300];
    unsigned char *last = bytes + 299;
    printf("%d %d\n", (int)(last - bytes), last - bytes == 299);
    int sorted[6] = { 2, 4, 6, 8, 10, 12 };
    const int *hit = search(sorted, sorted + 6, 10);
    printf("%d %d\n", hit ? (int)(hit - sorted) : -1, search(sorted, sorted + 6, 5) == NULL);
    int i = 9;
    while (&numbers[i] > numbers) i -= 4;
    printf("%d\n", i);
    return 0;
}
