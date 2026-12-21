// Bit-fields: reading, writing, promotion, initializers and neighbours left alone.
#include <stdio.h>
#include <string.h>

struct Flags { unsigned ready : 1, mode : 3; int level : 4; _Bool on : 1; unsigned : 0; unsigned id : 20; };
struct Packed { unsigned char tag; unsigned long wide : 37; int low : 5; unsigned rest : 31; char end; } __attribute__((packed));
struct Tight { unsigned char a : 3; int b : 10; } __attribute__((packed));
union Word { unsigned all; struct { unsigned lo : 4, mid : 8, hi : 20; }; };
struct Ip { unsigned char ihl : 4, version : 4; unsigned char tos; unsigned short len; };
struct Long { unsigned long full : 64; long sign : 33; };

struct Flags global = { .mode = 5, .level = -3, .on = 7, .id = 0xABCDE };
static struct Flags list[3] = { { 1, 2, 3, 0, 4 }, [2] = { .ready = 1, .ready = 0, .mode = 9 } };
const struct Packed packed = { 0xEE, 0x1234567890, -7, 0x7FFFFFFF, 'z' };

static void show(const struct Flags *f) {
    printf("%u %u %d %d %u\n", f->ready, f->mode, f->level, f->on, f->id);
}
static int classify(struct Flags f) { switch (f.mode) { case 5: return 50; case 7: return 70; default: return -1; } }

int main(void) {
    show(&global); show(&list[0]); show(&list[2]);
    printf("%x %lx %d %x %c\n", packed.tag, (unsigned long)packed.wide, packed.low, packed.rest, packed.end);
    struct Flags f = { 0 };
    f.ready = 3; f.mode = 15; f.level = 9; f.on = 256; f.id = -1;
    show(&f);
    f.mode += 2; f.level--; ++f.id; f.on = !f.on; f.ready ^= 1;
    show(&f);
    printf("%d %d %d\n", f.mode - 5 < 0, (f.mode = 12), f.level++);
    printf("%d %d\n", classify(global), classify(f));
    f.level = f.mode = 6;
    printf("%d %u %d\n", f.level, f.mode, (f.id - 1) < 0);

    unsigned char guard[8];
    memset(guard, 0xFF, sizeof guard);
    struct Tight *t = (struct Tight *)&guard[2];
    t->a = 0; t->b = 0;
    for (int i = 0; i < 8; i++) printf("%02x ", guard[i]);
    printf("%zu\n", sizeof *t);
    t->b = -300;
    printf("%d %u\n", t->b, t->a);

    union Word w;
    w.all = 0;
    w.hi = 0xFFFFF; w.lo = 5;
    printf("%x\n", w.all);
    struct Ip ip = { .version = 4, .ihl = 5, .len = 40 };
    unsigned char *raw = (unsigned char *)&ip;
    printf("%02x %d\n", raw[0], ip.ihl * 4);
    struct Long l = { ~0UL, -1 };
    printf("%lx %ld\n", (unsigned long)l.full, (long)l.sign);
    l.full >>= 60; l.sign = 1L << 32;
    printf("%lx %ld\n", (unsigned long)l.full, (long)l.sign);
    struct Flags copy = f, *p = &copy;
    p->id = 77;
    printf("%u %u\n", f.id, p->id);
    for (p->mode = 0; p->mode < 7; p->mode++) f.id += p->mode;
    printf("%u %d\n", f.id, p->ready && p->on);
    return 0;
}
