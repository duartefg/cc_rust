// `++x` and `--x`, whose value is the new one, for every kind of place and type.
#include <stdio.h>

int global = 5;
int calls;
struct Point { int x; short s; int arr[3]; };

int reset(void) { global = 100; return 1; }
int next(void) { return ++calls; }
int last(const char *s) { while (*++s); return *--s; }
int stack[8], top;
void push(int v) { stack[top++] = v; }
int pop(void) { return stack[--top]; }

int main(void) {
    int i = 0;
    printf("%d ", ++i); printf("%d ", i); printf("%d ", --i); printf("%d\n", i);
    int a[5] = { 10, 20, 30, 40, 50 };
    i = -1;
    while (++i < 5) printf("%d ", a[i]);
    printf("\n");
    for (i = 5; --i >= 0;) printf("%d ", a[i]);
    printf("\n");
    int *p = a;
    printf("%d ", *++p); printf("%d ", ++*p); printf("%d ", *p++); printf("%d ", *--p); printf("%d\n", -- * p);
    printf("%d %d\n", a[0], a[1]);

    unsigned char uc = 255; signed char sc = 127; unsigned short us = 0; unsigned u = 0;
    int wide = ++uc;
    printf("%d ", wide); wide = ++sc; printf("%d ", wide); wide = --us; printf("%d ", wide);
    printf("%u\n", --u);
    unsigned long ul = 0; long l = 2147483647; double d = 0.5; float f = 1.5f;
    printf("%lu ", --ul); printf("%ld ", ++l); printf("%g ", ++d); printf("%g\n", --f);

    struct Point pt = { 1, 2, { 3, 4, 5 } }, *q = &pt;
    printf("%d ", ++q->x); printf("%d ", --q->s); printf("%d ", ++q->arr[2]);
    printf("%d %d %d\n", pt.x, pt.s, pt.arr[2]);
    int k = 0;
    a[++k] = 7; a[++k] += 8;
    printf("%d %d %d ", k, a[1], a[2]);
    printf("%d ", - ++k); printf("%d ", !--k); printf("%d\n", ~++k);

    // The value stays what it was when the assignment was made
    global = 5; printf("%d\n", ++global * reset());
    global = 5; printf("%d\n", (global += 2) * reset());
    global = 5; printf("%d\n", (global = 3) + reset());
    global = 5; printf("%d\n", global++ + reset());
    printf("%d ", next()); printf("%d ", next() + next()); printf("%d\n", calls);
    push(1); push(2); push(3);
    int diff = pop(); diff -= pop();
    printf("%d %d\n", diff, pop());
    printf("%d %d\n", last("abc"), (int)sizeof(++i));
    return 0;
}
