// expect-error: cannot apply `%` to `double _Complex` and `int`
// expect-error: cannot apply `<` to `double _Complex` and `double`
// expect-error: cannot apply `++`/`--` to this type
// expect-error: cannot apply `<<=` to `double _Complex` and `int`
// expect-error: `__builtin_complex` needs two `float` or two `double` values
// expect-error: `__real__` needs a number, not `double _Complex*`
// expect-error: `long double _Complex` values are not supported yet
// expect-error: cannot apply `&=` to `int` and `double _Complex`
// Complex numbers have `+ - * / == !=`, and parts of `float` or `double` only
#include <complex.h>

double complex big(void);

void f(double complex z, double complex *p, int n) {
    int r = z % 2;
    int lt = z < 1.0;
    z++;
    *p <<= 1;
    double complex w = __builtin_complex(1.0, 2.0f);
    (void)w;
    double x = __real__ p;
    long double complex wide;
    n &= z;
    (void)r; (void)lt; (void)x; (void)wide;
}
