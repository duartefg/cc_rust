// expect-exit: 42
// A `\` at the end of a line joins it with the next one, even inside a token
#include <string.h>
#define STR "m\
n"
#define NAME(x) #x
#define NO_SPACE\
(x) x
#define ESCAPE "a\\
tb"
/* it's \
fine */ // a comment that goes on \
int first = 1;
int fir\
st = __LINE__;
int after = __LINE__;

int ma\
in(void) {
    int t = 0, long\
_name = 1\
2;
    t += strcmp("a\
b\n\
c", "ab\nc") == 0;                       // 1
    t += strcmp(STR, "mn") == 0;         // 2
    t += strcmp(NAME(p\
q), "pq") == 0;                          // 3
    t += strcmp(ESCAPE, "a\tb") == 0;    // 4
    t += '\
z' == 'z';                               // 5
    t += sizeof "\x4\
1" == 2;                                 // 6
    long_name +\
= 3;
    t += long_name;                      // 21
    t += 1 <\
< 2;                                     // 25
    t += first == 15 && after == 16;     // 26
    t += __LINE__ == 40;                 // 27
    int x = NO_SPACE(15); /* it's " */ t += x; // \\
    t = 0;   // Part of the comment
    return t;
}
