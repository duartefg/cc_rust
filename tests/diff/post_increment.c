// `x++` and `x--` used as a value give the one before the change
#include <stdio.h>
#include <stdlib.h>

struct Buf { char data[8]; int len; const char *read; };
int next_id = 10;

static int take_id(void) { return next_id++; }
static void push(struct Buf *b, char c) { b->data[b->len++] = c; }
static int length(const char *s) {
    int n = 0;
    while (*s++) n++;
    return n;
}
static void copy(char *to, const char *from) { while ((*to++ = *from++) != 0) { } }

int shared;
int reset_shared(void) { shared = 100; return 1; }

int main(void) {
    int i = 5, n = 3, rounds = 0;
    int a = i++, b = i--;
    printf("%d %d %d\n", a, b, i);
    while (n-- > 0) rounds++;
    printf("%d %d\n", rounds, n);
    n = 3;
    while (n--) rounds++;
    printf("%d %d\n", rounds, n);
    int k = 0, t[4];
    t[k++] = 7; t[k++] = 8; t[k++] = 9;
    printf("%d %d %d %d\n", t[0], t[1], t[2], k);
    printf("%d ", take_id());
    printf("%d ", take_id());
    printf("%d\n", next_id);

    struct Buf buf;
    buf.len = 0;
    push(&buf, 'x'); push(&buf, 'y');
    buf.data[buf.len] = 0;
    buf.read = buf.data;
    char first = *buf.read++;
    printf("%s %d %c %s\n", buf.data, buf.len, first, buf.read);
    printf("%d\n", length("seven77"));
    char *heap = malloc(16);
    if (!heap) return 1;
    copy(&heap[0], "copied");
    printf("%s\n", heap);
    free(heap);

    double d = 1.5; float f = 2.5f;
    double od = d--; float of = f++;
    printf("%g %g %g %g\n", od, d, of, f);
    char c = 127; unsigned char uc = 0; short s = -1; unsigned long big = 0; long l = -5;
    int oc = c--, ouc = uc--, os = s++;
    unsigned long obig = big--;
    printf("%d %d %d %d %d %d %lu %lu %ld\n", oc, c, ouc, uc, os, s, obig, big, l++ * 2);
    printf("%d\n", i++ + 10);
    printf("%d\n", (i++ > 6 ? i : -i));
    for (int x = 0, y = 3; x++ < y--; ) printf("%d%d ", x, y);
    printf("\n");
    // An assignment's value stays what it was, whatever changes the variable next
    shared = 5; printf("%d\n", (shared += 2) * reset_shared());
    shared = 5; printf("%d\n", (shared = 3) + reset_shared());
    shared = 5; printf("%d\n", shared++ + reset_shared());
    return a;
}
