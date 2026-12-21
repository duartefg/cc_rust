// expect-error: `long double` values are not supported yet
// expect-error: `long double` values are not supported yet
// expect-error: `long double` values are not supported yet
// `long double` can be declared (headers do), but no value of it computed yet
long double scale(long double x);
typedef long double wide;
struct Holder {
    char tag;
    wide w;
};

int main(void) {
    int size_ok = sizeof(struct Holder) == 32 && sizeof(long double) == 16;
    long double local = 1;
    return scale(2.0) > 1 && size_ok;
}
