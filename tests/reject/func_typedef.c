// expect-error: conflicting types for `twice`: declared as `int (int)`, now `long (int)`
// expect-error: a function cannot be initialized like a variable
// expect-error: `limit` is already defined as an enumerator
// expect-error: cannot find value `__func__` in this scope
typedef int unary(int);
typedef long wide(int);
enum { limit = 1 };
unary twice;
wide twice;
unary once = 0;
unary limit;
const char *name = __func__;

int main(void) { return 0; }
