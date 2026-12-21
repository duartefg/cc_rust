// expect-error: dereference of null pointer `s.buf`
// expect-error: dereference of null pointer `t.in.next`
// expect-error: call through `writable.open`, which may be null
// expect-error: call through `ops.close`, which may be null
// A list leaves the pointers it does not mention null
struct S { int n; char *buf; struct { int *next; } in; };
struct Ops { int (*open)(void); int (*close)(void); };
static int one(void) { return 1; }
const struct Ops ops = { .open = one };
struct Ops writable = { one, one };

int main(void) {
    struct S s = { 0 };
    struct S t = { .n = 1 };
    int r = ops.open();        // `const` and set: never null
    r += s.buf[0];
    r += *t.in.next;
    r += writable.open();      // Any call may have changed it
    return r + ops.close();
}
