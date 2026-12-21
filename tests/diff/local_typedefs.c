// `typedef` inside functions: names that last until the end of their block, and that
// variables, parameters and inner typedefs can hide
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
typedef int T;
struct S { int a; };
typedef struct S GS;
static int params(int T) { return T * 2; }
int main(void) {
    typedef unsigned char byte;
    typedef struct Node Node;
    struct Node { int v; Node *next; };
    typedef int Pair[2], *IntPtr;
    byte b = 300;
    Node n2 = { 2, NULL }, n1 = { 1, &n2 };
    Pair pr = { 3, 4 };
    IntPtr ip = &pr[1];
    printf("%d %d %d %zu %d\n", b, n1.next->v, *ip, sizeof(Pair), params(5));
    {
        int T = 7;          // hides the typedef
        int x = T * 2;
        printf("%d\n", x);
        {
            typedef double T;
            T d = 1.5;
            printf("%.1f %zu\n", d, sizeof(T));
        }
        printf("%d\n", T);
    }
    T after = 9;
    for (int T = 0; T < 2; T++) printf("loop %d\n", T);
    T again = 10;
    typedef __typeof__(after) Same;
    Same s = 11;
    typedef struct { int x, y; } Point;
    Point pts[2] = { { 1, 2 }, { 3, 4 } };
    Point *pp = malloc(sizeof(Point));
    if (!pp) return 1;
    *pp = pts[1];
    printf("%d %d %d %d %d\n", after, again, s, pts[0].y, pp->x);
    free(pp);
    typedef int (*Fn)(int);
    Fn f = params;
    typedef int Fun(int);
    Fun *g = params;
    printf("%d %d\n", f(1), g(2));
    {
        struct S2 { double d; };
        GS outer = { 5 };
        printf("%d %zu\n", outer.a, sizeof(GS));
    }
    switch (b) { case 44: { typedef long L; L l = 1; printf("%zu\n", sizeof l); } }
    int r = ({ typedef short Sh; Sh v = 3; v; });
    printf("%d\n", r);
    typedef int Wide __attribute__((aligned(16)));
    struct Holder { char c; Wide w; };
    printf("%zu %zu\n", offsetof(struct Holder, w), sizeof(struct Holder));
    return 0;
}
