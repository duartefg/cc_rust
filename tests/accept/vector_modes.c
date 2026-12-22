// expect-exit: 42
// Vector modes (`mode(V4SF)`), which gcc warns are deprecated but glibc's <bits/link.h> may
// use, and `aligned(16)` lowering a vector typedef's alignment, as there. The layout is gcc's.
#include <stddef.h>
typedef float ymm __attribute__ ((__vector_size__ (32), __aligned__ (16)));
typedef float zmm __attribute__ ((__vector_size__ (64), __aligned__ (16)));
typedef float xmm4 __attribute__ ((__mode__ (__V4SF__)));
typedef int v4si __attribute__ ((mode (V4SI)));
typedef long v2di __attribute__ ((mode (V2DI)));
struct R { char c; ymm y; zmm z; xmm4 x; v4si i; v2di d; };
_Static_assert(sizeof(struct R) == 160 && offsetof(struct R, y) == 16 && offsetof(struct R, z) == 48, "R");
_Static_assert(offsetof(struct R, x) == 112 && offsetof(struct R, i) == 128 && offsetof(struct R, d) == 144, "R");
_Static_assert(_Alignof(struct R) == 16 && sizeof(xmm4) == 16 && sizeof(v2di) == 16, "R");
int main(void) { return 42; }
