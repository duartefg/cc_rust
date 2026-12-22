// gcc's built-in forms of library functions, as lz4 and SQLite use them: `__builtin_memcpy`
// is `memcpy`, declared by the header the program includes, and checked the same way
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !__has_builtin(__builtin_memcpy) || !__has_builtin(__builtin_floor) || __has_builtin(__builtin_no_such)
#error "__has_builtin"
#endif

static unsigned read32(const void *p) {
    unsigned v;
    __builtin_memcpy(&v, p, sizeof v);
    return v;
}

int main(void) {
    unsigned char bytes[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    char text[16] = "abcdef";
    __builtin_memmove(text + 2, text, 4);
    __builtin_memset(text + 6, '!', 2);
    text[8] = 0;
    char *copy = __builtin_malloc(__builtin_strlen(text) + 1);
    if (!copy) return 1;
    __builtin_strcpy(copy, text);
    printf("%08x %s %s %d\n", read32(bytes + 1), text, copy, __builtin_memcmp(copy, text, 8));
    __builtin_free(copy);
    printf("%.1f %.1f %.1f %d\n", __builtin_floor(2.7), __builtin_ceil(-2.3), __builtin_fabs(-4.5),
           __builtin_abs(-9));
    return 0;
}
