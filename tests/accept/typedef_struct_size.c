// expect-exit: 107
// A struct used through a typedef gets its full size: locals of type `P` used to be
// laid out with 0 bytes, so `x`, `y` and `guard` overwrote each other.
struct P { int a; double b; };
typedef struct P P;

int set(P *p) {
    p->b = 2.5;
    p->a = 7;
    return 0;
}

int main() {
    int guard = 99;
    P x;
    P y;
    set(&x);
    set(&y);
    y.a = 1;
    if (sizeof(P) != 16 || sizeof x != 16) return 1;
    return x.a + y.a + guard;
}
