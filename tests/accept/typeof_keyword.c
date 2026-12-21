// expect-exit: 42
// `typeof` without underscores is a keyword in GNU C and C23
#define SWAP(a, b) do { typeof(a) t_ = (a); (a) = (b); (b) = t_; } while (0)
typedef typeof(sizeof(0)) Size;
int main(void) {
    int a = 2, b = 40;
    SWAP(a, b);
    typeof(a) *p = &a;
    Size size = sizeof(typeof(*p));
    return *p + b + (size != 4);
}
