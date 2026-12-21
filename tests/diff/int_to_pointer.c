// Integers cast to pointers: constants, and addresses that were turned into numbers
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct Case { int id; char *want; const void *mark; };
static struct Case cases[] = { { 1, (char *)1, (void *)-1 }, { 2, (char *)0, (void *)0 }, { 3, (char *)0x123456789aL, "s" } };
static void *const failed = (void *)-1;
#define TAG(p, t) ((void *)((uintptr_t)(p) | (t)))
#define UNTAG(p) ((void *)((uintptr_t)(p) & ~(uintptr_t)3))

static void *align(void *p, size_t a) { return (void *)(((uintptr_t)p + a - 1) & ~(a - 1)); }
static void *from_int(int n) { return (void *)(long)n; }
static void *from_narrow(int i, unsigned u, char c, int which) {
    return which == 0 ? (void *)(intptr_t)i : which == 1 ? (void *)(uintptr_t)u : (void *)(intptr_t)c;
}
static void release(long address) { free((void *)address); }

int main(void) {
    for (int i = 0; i < 3; i++) printf("%d %p %d\n", cases[i].id, (void *)cases[i].want, cases[i].mark == failed);
    int x = 5;
    void *tagged = TAG(&x, 1);
    printf("%d %d\n", (int)((uintptr_t)tagged & 3), *(int *)UNTAG(tagged));
    printf("%p %p %p\n", from_narrow(-2, 0, 0, 0), from_narrow(0, 4000000000u, 0, 1), from_narrow(0, 0, -3, 2));
    printf("%ld %d\n", (long)from_int(-7), from_int(0) == NULL);

    char *raw = malloc(64);                      // Freed by the program, through the number
    if (!raw) return 1;
    int *aligned = align(raw, 32);
    aligned[0] = 9;
    printf("%d %d\n", aligned[0], (int)((uintptr_t)aligned % 32));
    uintptr_t kept = (uintptr_t)raw;
    free((void *)kept);

    int *other = malloc(sizeof(int));
    if (!other) return 1;
    *other = 3;
    printf("%d\n", *other);
    release((long)other);

    int *third = malloc(sizeof(int));            // The number is only printed
    if (!third) return 1;
    *third = 4;
    printf("%d %d\n", (uintptr_t)third != 0, *third);
    free(third);
    return 0;
}
