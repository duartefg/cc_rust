// Regression tests: short-circuit `&&`/`||`, struct copy, and >6 call arguments.
int printf(const char *fmt, int a, int b, int c);

struct Wide { int a; int b; int c; int d; };
struct Odd { int a; int b; char c; };

int bump(int *counter) {
    *counter = *counter + 1;
    return 1;
}

int sum8(int a, int b, int c, int d, int e, int f, int g, char h) {
    return a + b + c + d + e + f + g * 100 + h * 1000;
}

int main(void) {
    // Short-circuit: the rhs must only run when needed (2 of 4 calls)
    int calls = 0;
    int *null_ptr = 0;
    int sc = (0 && bump(&calls)) + (1 || bump(&calls))
           + (1 && bump(&calls)) + (0 || bump(&calls));
    if (null_ptr != 0 && *null_ptr == 1) {
        sc = 100;
    }

    // Struct copy: all bytes, including through a pointer and odd-sized structs
    struct Wide w; w.a = 1; w.b = 2; w.c = 3; w.d = 4;
    struct Wide w2; w2 = w;
    struct Wide w3; struct Wide *wp = &w3; *wp = w2;
    struct Odd o; o.a = 5; o.b = 6; o.c = 'x';
    struct Odd o2; o2 = o;
    int copied = w2.d + w3.c * 10 + o2.c;

    // More than 6 arguments: 7th and 8th go on the stack
    int many = sum8(1, 2, 3, 4, 5, 6, 7, 8);

    printf("sc=%d/%d copied=%d", sc, calls, copied);
    printf(" many=%d\n", many, 0, 0);
    return 0;
}
