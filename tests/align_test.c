// System V AMD64 requires %rsp % 16 == 0 at every `call`; exits non-zero otherwise.
int chk0(void);
int chk1(int a);
int chk2(int a, int b);
int chk3(int a, int b, int c);
int chk7(int a, int b, int c, int d, int e, int f, int g);
int chk8(int a, int b, int c, int d, int e, int f, int g, int h);
int chk9(int a, int b, int c, int d, int e, int f, int g, int h, int i);

int main(void) {
    int x = 1;
    return chk0() + chk1(x) + chk2(x, x + 1) + chk3(x, x * 2, x + x)
         + chk7(1, 2, 3, 4, 5, 6, 7) + chk8(1, 2, 3, 4, 5, 6, 7, 8)
         + chk9(1, 2, 3, 4, 5, 6, 7, 8, 9);
}
