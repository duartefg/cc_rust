// `transparent_union`: a parameter of such a union takes a value of any of its members'
// types, passed as the first member, which is how glibc's <sys/socket.h> declares `bind`,
// `connect` and the others for gcc. On a typedef, as there, or after the union's `}`.
#include <stdio.h>

struct Addr { int family; };
struct Inet { int family; int port; };
struct Local { int family; char path[16]; };

typedef union {
    struct Addr *addr;
    struct Inet *inet;
    struct Local *local;
} AddrArg __attribute__((__transparent_union__));

typedef union {
    const struct Addr *addr;
    const struct Inet *inet;
    const struct Local *local;
} ConstAddrArg __attribute__((transparent_union));

union __attribute__((transparent_union)) Number {
    int i;
    unsigned u;
};

union Status { long l; unsigned long ul; } __attribute__((transparent_union));

static int family_of(ConstAddrArg a) {
    return a.addr ? a.addr->family : -1;
}

static void set_family(AddrArg a, int family) {
    a.addr->family = family;
}

static int twice(union Number n) {
    return n.i * 2;
}

static long negate(union Status s) {
    return -s.l;
}

int main(void) {
    struct Inet in = { 2, 80 };
    struct Local local = { 1, "/tmp/sock" };
    struct Addr addr = { 0 };
    set_family(&in, 10);
    set_family(&local, 3);
    set_family(&addr, 7);
    printf("%d %d %d %d\n", family_of(&in), family_of(&local), family_of(&addr), family_of(0));
    const struct Inet *cin = &in;
    printf("%d %d\n", family_of(cin), in.port);

    AddrArg whole = { .inet = &in };
    set_family(whole, 4);
    printf("%d\n", family_of(whole.addr));

    int (*f)(ConstAddrArg) = family_of;
    printf("%d\n", f(&local));

    unsigned u = 21;
    printf("%d %d %d\n", twice(u), twice(-4), twice('a'));
    unsigned long big = 5;
    printf("%ld %ld\n", negate(big), negate(3L));
    return 0;
}
