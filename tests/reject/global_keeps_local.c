// expect-error: dangling pointer: global variable `text` can still hold the address of `buf` when `buf` goes out of scope
// expect-error: dangling pointer: global variable `number` can still hold the address of `x` when `x` goes out of scope
// expect-error: dangling pointer: global variable `number` can still hold the address of `param` when `param` goes out of scope
// expect-error: dangling pointer: global variable `state.in.name` can still hold the address of `name` when `name` goes out of scope
// expect-error: dangling pointer: global variable `table` can still hold the address of `item` when `item` goes out of scope
// expect-error: dangling pointer: global variable `table` can still hold the address of `second` when `second` goes out of scope
// expect-error: dangling pointer: static variable `last` can still hold the address of `once` when `once` goes out of scope
// expect-error: dangling pointer: global variable `number` can still hold the address of `early` when `early` goes out of scope
// expect-error: dangling pointer: global variable `state.in.name` can still hold the address of `copied` when `copied` goes out of scope
// expect-error: dangling pointer: global variable `number` can still hold the address of `turn` when `turn` goes out of scope
// expect-error: dangling pointer: global variable `text` can still hold the address of `alias` when `alias` goes out of scope
// expect-error: dangling pointer: global variable `number` can still hold the address of `inner` when `inner` goes out of scope
// A global variable must not keep the address of a local that is gone.
struct Inner { int n; const char *name; };
struct State { int id; struct Inner in; } state;
const char *text;
const int *number;
int *table[4];
void work(void);

void array(void) { char buf[4]; buf[0] = 0; text = buf + 1; }
void plain(void) { int x = 1; number = &x; work(); }
void parameter(int param) { number = &param; }
void member(void) { char name[4]; name[0] = 0; state.in.name = name; state.in.n = 1; }
void element(int i) { int item = 1; table[i] = &item; }
void other_element(void) { int second = 1; table[1] = &second; table[2] = 0; }
void keep(void) { static int *last; int once = 1; last = &once; }
int some_paths(int c) {
    int early = 1;
    number = &early;
    if (c) return 1;
    number = 0;
    return 0;
}
void whole(void) {
    char copied[4];
    copied[0] = 0;
    struct State s = { 1, { 2, copied } };
    state = s;
}
void loop(void) {
    for (int i = 0; i < 3; i++) { int turn = i; number = &turn; }
    number = 0;
}
void through(void) { char alias[4]; alias[0] = 0; char *p = alias; const char *q = p; text = q; }

int main(void) {
    { int inner = 1; number = &inner; }
    work();
    return 0;
}
