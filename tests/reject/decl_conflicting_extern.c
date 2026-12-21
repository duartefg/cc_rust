// expect-error: conflicting types for `limit`: declared as `int`, now `long`
extern int limit;
long limit = 10;

int main(void) {
    return 0;
}
