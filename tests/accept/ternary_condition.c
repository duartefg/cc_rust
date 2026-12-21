// expect-exit: 42
// `?:` as a condition: each arm goes on by itself, so what an arm set is known afterwards.
#include <stdlib.h>
struct Value { int tag; int i; double f; struct Value *next; };
#define TO_NUM(v, n) ((v)->tag == 1 ? ((n) = (v)->f, 1) : ((v)->tag == 0 ? ((n) = (double)(v)->i, 1) : 0))

static int add(const struct Value *a, const struct Value *b) {
    double x, y;
    if (TO_NUM(a, x) && TO_NUM(b, y)) return (int)(x + y);
    return -1;
}
static int not_set(const struct Value *a) {
    double x;
    if (!TO_NUM(a, x)) return 1;
    return (int)x;
}
static int loop(const struct Value *v, int n) {
    int i = 0, s = 0;
    while (i < n ? v[i].tag != 2 : 0) s += v[i++].i;
    return s;
}
static int null_arm(struct Value *(*get)(void), int c) {
    struct Value *p = c ? get() : NULL;
    if (p ? p->tag == 0 : 0) return p->i;
    return 0;
}
static struct Value seven = { 0, 7, 0, NULL };
static struct Value *get_seven(void) { return &seven; }

int main(void) {
    struct Value v[4] = { { 0, 5, 0, NULL }, { 1, 0, 2.5, NULL }, { 0, 3, 0, NULL }, { 2, 100, 0, NULL } };
    int t = add(&v[0], &v[1]);                          // 7
    t += add(&v[0], &v[3]);                             // -1
    t += not_set(&v[3]) + not_set(&v[2]);               // 1 + 3
    t += loop(v, 4) + loop(v, 1);                       // 8 + 5
    t += null_arm(get_seven, 1) + null_arm(get_seven, 0);   // 7
    int calls = 0;
    if (t > 0 ? (calls++, t < 0) : 1) t = 0;
    if (t > 0 ? 0 : (calls++, 1)) t = 0;
    return t + calls + ((t ? 1 : 0) ? 11 : 0);          // 30 + 1 + 11
}
