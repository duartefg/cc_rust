// expect-error: a constructor cannot have parameters
// expect-error: a destructor cannot have parameters
// expect-error: a priority must be from 0 to 65535
// expect-error: a priority must be from 0 to 65535
// Constructors and destructors are called with no arguments, and priorities have a range
static int n;
__attribute__((constructor)) static void with_arg(int x) { n = x; }
__attribute__((destructor)) static void variadic(void *p, ...) { (void)p; }
__attribute__((constructor(70000))) static void too_late(void) { n = 1; }
__attribute__((destructor(-1))) static void negative(void) { n = 2; }
int main(void) { return n; }
