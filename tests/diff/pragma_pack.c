// `#pragma pack(N)` caps the alignment of struct members, as in system headers
#include <stdio.h>
#include <stddef.h>
#include <string.h>

#pragma pack(push, 1)
struct Header { char tag; int length; double value; short flags; };
#pragma pack(push, 4)
struct Four { char c; double d; long l; };
#pragma pack(pop)
struct StillOne { char c; long l; };
#pragma pack(pop)
struct Natural { char c; long l; };

#pragma pack(2)
struct Bits { char c; unsigned a : 3; unsigned b : 30; unsigned long d : 40; };
struct Inner { char c; int i; };
struct Outer { char c; struct Inner in; int last; };
#pragma pack()

_Pragma("pack(push, 2)")
struct ViaOperator { char c; int i; };
_Pragma("pack(pop)")

#define PACKED_BEGIN _Pragma("pack(push, 1)")
#define PACKED_END _Pragma("pack(pop)")
PACKED_BEGIN
struct Message { unsigned char kind; unsigned int id; unsigned short size; };
PACKED_END

#pragma pack(push, outer, 1)
#pragma pack(push, 8)
#pragma pack(pop, outer)
struct AfterNamedPop { char c; int i; };

static int sum(struct Header h) { return h.tag + h.length + (int)h.value + h.flags; }
static struct Message make(unsigned id) { struct Message m = { 7, id, 3 }; return m; }

#define SHOW(T) printf(#T " %zu %zu\n", sizeof(struct T), offsetof(struct { char c; struct T t; }, t))
int main(void) {
    SHOW(Header); SHOW(Four); SHOW(StillOne); SHOW(Natural); SHOW(Bits); SHOW(Inner); SHOW(Outer);
    SHOW(ViaOperator); SHOW(Message); SHOW(AfterNamedPop);
    printf("%zu %zu %zu\n", offsetof(struct Header, length), offsetof(struct Header, value), offsetof(struct Four, l));
    struct Header h = { 1, 1000, 2.5, 7 };
    struct Header list[3];
    for (int i = 0; i < 3; i++) { list[i] = h; list[i].length += i; list[i].value *= i; }
    printf("%d %d %.1f %d\n", sum(h), list[2].length, list[2].value, sum(list[1]));
    int *misaligned = &list[1].length;
    *misaligned += 5;
    printf("%d\n", list[1].length);
    struct Bits b;
    memset(&b, 0, sizeof(b));
    b.a = 5; b.b = 123456789; b.d = 0xabcdef1234;
    printf("%u %u %lx %zu\n", b.a, b.b, (unsigned long)b.d, sizeof(b));
    struct Outer o = { 'x', { 'y', 42 }, 99 };
    printf("%c %d %d %zu\n", o.in.c, o.in.i, o.last, offsetof(struct Outer, last));
    struct Message m = make(0x01020304);
    unsigned char bytes[sizeof(m)];
    memcpy(bytes, &m, sizeof(m));
    for (size_t i = 0; i < sizeof(m); i++) printf("%02x", bytes[i]);
    printf(" %u\n", m.id);
    return 0;
}
