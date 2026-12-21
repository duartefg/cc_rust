// expect-error: conflicting types for `area`: declared as `int (int, int)`, now `long (int, int)`
int area(int w, int h);
long area(int w, int h);

int main(void) {
    return 0;
}
