// Enums against gcc: enumerator values and types, the integer type of each enum, block
// scope, and constant expressions in `case` labels, array sizes and initializers
#include <stdio.h>
#include <ctype.h>
#include <math.h>

enum Color { RED, GREEN = 5, BLUE, LAST = BLUE + 10, ALIAS = GREEN, };
enum Signed { MINUS = -3, ZERO_ISH, BELOW };
enum { FLAG_A = 1 << 0, FLAG_B = 1 << 1, FLAG_C = 1 << 2, ALL = FLAG_A | FLAG_B | FLAG_C };
enum Wide { BIT31 = 1u << 31, AFTER, SMALL = 1 };
enum Huge { BIG = 0x100000000, BIGGER };
enum Mixed { NEG = -1, TOP = 0x80000000 };
enum Chars { LETTER = 'a', NEXT_LETTER, SIZE = sizeof(long) * 2, CAST = (int)2.9 };

typedef enum Color Color;
typedef enum { OFF, ON } Switch;
typedef struct {
    enum Kind { INT_KIND, STR_KIND } kind;
    Switch state;
    int slots[STR_KIND + 2];
} Item;

int table[BLUE];
enum Color favorite = BLUE;
const enum Color fixed = GREEN;
static int flags = FLAG_A | FLAG_C;

enum Color next_color(enum Color c) {
    switch (c) {
        case RED: return GREEN;
        case GREEN: return BLUE;
        case BLUE + 0:
        default: return RED;
    }
}

const char *describe(int n) {
    switch (n) {
        case -1: return "minus one";
        case MINUS: return "MINUS";
        case FLAG_A | FLAG_B: return "A|B";
        case 'x': return "x";
        case (LAST - 1) * 2: return "computed";
        case sizeof(int): return "sizeof";
    }
    return "other";
}

int scoped(void) {
    enum { N = 3 };
    int total = N;
    {
        enum { N = 40 };
        enum Color { TEAL = 100 };
        enum Color c = TEAL;
        int inner[N];
        total += sizeof(inner) / sizeof(inner[0]) + c;
    }
    char buf[10];
    enum { LEN = sizeof(buf) / sizeof(buf[0]) };   // Uses a local
    struct Local { enum { P, Q, R } e; int data[R + LEN]; } s;
    s.e = R;
    s.data[LEN] = 1000;
    for (enum { FROM = 2, TO = 5 } i = FROM; i < TO; i += 1) total += i;
    int RED = 7;   // Hides the enumerator
    enum Color outer = BLUE;
    return total + N + s.e + s.data[LEN] + sizeof(s) + RED + outer;
}

int main(void) {
    printf("%d %d %d %d %d\n", RED, GREEN, BLUE, LAST, ALIAS);
    printf("%d %d %d %d\n", MINUS, ZERO_ISH, BELOW, ALL);
    printf("%d %d %d %d\n", LETTER, NEXT_LETTER, SIZE, CAST);
    printf("%u %u %u\n", BIT31, AFTER, SMALL);
    printf("%lu %lu %ld %ld\n", (unsigned long)BIG, (unsigned long)BIGGER, (long)NEG, (long)TOP);
    printf("sizes %zu %zu %zu %zu %zu\n", sizeof(enum Color), sizeof(enum Signed), sizeof(enum Wide),
           sizeof(enum Huge), sizeof(enum Mixed));
    printf("constant sizes %zu %zu %zu\n", sizeof(RED), sizeof(NEG), sizeof(SMALL));

    // The enum without negative values is unsigned; its enumerators are `int`
    enum Color c = RED;
    enum Signed s = ZERO_ISH;
    printf("signs %d %d %d %d\n", c - 1 > 0, RED - 1 > 0, s < 0, SMALL - 2 > 0);

    Item item;
    item.kind = STR_KIND;
    item.state = ON;
    item.slots[STR_KIND] = 9;
    c = next_color(next_color(c));
    enum Color *p = &c;
    *p += 1;
    printf("item %d %d %d size %zu, color %d\n", item.kind, item.state, item.slots[1], sizeof(Item), c);
    printf("globals %zu %d %d %d\n", sizeof(table) / sizeof(table[0]), favorite, fixed, flags);
    for (int i = -4; i < 6; i += 1) printf("%s, ", describe(i));
    printf("%s, %s\n", describe('x'), describe(30));
    printf("scoped %d\n", scoped());

    // Headers that need enum
    printf("ctype %d %d %d %c\n", isdigit('7') != 0, isalpha('7') != 0, isspace(' ') != 0, toupper('q'));
    printf("math %.3f %.3f %.1f\n", sqrt(2.0), fabs(-1.5), floor(2.7));
    return 0;
}
