// expect-error: `__float128` values are not supported yet
// expect-error: a struct with a `__float128` inside cannot be passed by value yet
// expect-error: a struct with a `__float128` inside cannot be passed by value yet
// expect-error: `__float128` values are not supported yet
// expect-error: `__float128` values are not supported yet
// expect-error: `__float128` values are not supported yet
// expect-error: a struct with a `__float128` inside cannot be passed by value yet
// expect-error: `__float128` values are not supported yet
// `__float128` can be declared, but no value of it can be computed yet
struct Q { int n; __float128 x; };
extern __float128 qget(void);
extern void qput(__float128 x);
extern struct Q qpair(void);
__float128 global;
struct Q make(void) { struct Q q = {0}; return q; }
void take(struct Q q) { (void)q; }
double f(__float128 *p, struct Q *q) {
    __float128 local;
    double d = *p;
    qput(1.0);
    struct Q r = qpair();
    return d + q->n + r.n + qget();
}
