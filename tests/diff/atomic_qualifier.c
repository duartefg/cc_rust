// `_Atomic` variables, struct members and pointers: `=`, `op=` and `++`/`--` on them are
// atomic built-ins, and a pointer steps by elements. Reading one is a plain load.
#include <stdio.h>
#include <stdint.h>
static _Atomic int counter;
static _Atomic(long) big = 5;
static int *_Atomic head;
static _Atomic unsigned char small = 250;
struct Stats { _Atomic int hits; int misses; };

int main(void) {
    int arr[4] = {10, 20, 30, 40};
    counter = 3;
    int a = counter++;
    int b = ++counter;
    counter += 10;
    counter -= 2;
    counter |= 0x40;
    counter &= 0x4f;
    counter ^= 1;
    int c = (counter = 7) + 1;
    printf("%d %d %d %d\n", a, b, c, counter);
    big--;
    long d = --big;
    printf("%ld %ld\n", d, big);
    head = arr;
    head++;
    head += 2;
    int *h = head--;
    int *now = head;
    if (now) printf("%d %d\n", *h, *now);
    small += 10;
    small++;
    printf("%u\n", small);
    struct Stats s = {0, 0};
    s.hits++;
    s.hits += 4;
    s.misses++;
    printf("%d %d\n", s.hits, s.misses);
    _Atomic int local = 1;
    _Atomic int *p = &local;
    (*p)++;
    *p += 5;
    printf("%d %zu\n", local, sizeof(_Atomic int));
    return 0;
}
