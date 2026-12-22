// expect-error: `__vector(4) float` values are not supported yet
// expect-error: `__vector(4) float` values are not supported yet
// expect-error: `__int128` values are not supported yet
// expect-error: `const __vector(4) float` values are not supported yet
// expect-error: a struct with a `__vector(4) float` inside cannot be passed by value yet
// expect-error: a struct with a `__int128` inside cannot be passed by value yet
// expect-error: `vector_size` needs an integer or floating type, not `int*`
// expect-error: a vector's size must be its element's size times a power of 2, up to 1024 bytes
// expect-error: a vector's size must be its element's size times a power of 2, up to 1024 bytes
// expect-error: this `mode` needs an integer type, not `float`
// Vectors and 128-bit integers can be declared, also in prototypes, but no value of them can
// be computed yet, nor can a struct with one inside be passed by value
typedef float v4sf __attribute__((vector_size(16)));
typedef unsigned long uword __attribute__((mode(TI)));
struct Wide { int n; __int128 w; };
struct Lanes { v4sf v; };

v4sf global_vector;
__int128 global_wide;
uword take(uword w);
v4sf first(const v4sf *p) { return *p; }
struct Lanes pass(struct Lanes l);
struct Wide make(void);

typedef int *bad_elem __attribute__((vector_size(16)));
typedef int bad_size __attribute__((vector_size(12)));
typedef double too_big __attribute__((vector_size(2048)));
typedef float bad_mode __attribute__((mode(TI)));

int main(void) {
    static struct Lanes lanes;
    pass(lanes);
    (void)make();
    v4sf *p = &lanes.v;
    return (int)sizeof(*p);
}
