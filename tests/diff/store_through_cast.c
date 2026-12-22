// Stores through a pointer cast to another type, `*(u16 *)p = v` with `char *p`, write the
// whole new type, as SQLite's digit pairs and lz4's unaligned writes do; so do compound
// assignments and increments through one
#include <stdio.h>
#include <string.h>

typedef unsigned short u16;
typedef unsigned int u32;
struct pair { short a, b; };

static const char digits[] = "00010203040506070809";

static void show(const char *label, const unsigned char *bytes, int n) {
    printf("%s:", label);
    for (int i = 0; i < n; i++) printf(" %02x", bytes[i]);
    printf("\n");
}

int main(void) {
    unsigned char buf[16];
    memset(buf, '-', sizeof buf);
    char *p = (char *)buf;
    void *v = buf + 8;

    *(u16 *)p = 0x4241;
    *(u32 *)(p + 2) = 0x44434241u;
    *(u16 *)&p[6] = *(const u16 *)&digits[14];
    show("stores", buf, 8);

    *(u16 *)p += 0x0101;
    (*(u32 *)(p + 2))++;
    *(u16 *)&p[6] |= 0x2020;
    show("updates", buf, 8);

    *(double *)v = 1.5;
    *(double *)v *= 3;
    printf("double %.2f\n", *(double *)v);

    ((struct pair *)p)->b = -2;
    *(struct pair *)(p + 4) = (struct pair){ 7, 8 };
    show("pairs", buf, 8);

    signed char *s = (signed char *)buf;
    *(short *)s = -300;
    *(long long *)(s + 8) = -1;
    show("signed", buf, 16);
    return 0;
}
