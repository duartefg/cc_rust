// expect-error: cannot subtract `int*` and `char*`
// expect-error: cannot order `int*` and `char*`
// expect-error: `struct Hidden` is an incomplete type
// expect-error: cannot apply binary operator to `int*` and `int*`
// expect-error: cannot apply binary operator to `int` and `int*`
struct Hidden;

int main(void) {
    int numbers[3];
    char text[3];
    int *p = numbers;
    char *c = text;
    struct Hidden *h = 0;
    long a = p - c;
    int b = p < c;
    long d = h - h;
    int *e = p + p;
    long f = 1 - p;
    return 0;
}
