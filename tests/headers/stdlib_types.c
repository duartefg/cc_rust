// More of the C library through its real headers: <stdlib.h>, <stdint.h> and
// <inttypes.h> (format macros pasted onto string literals), <limits.h>, <errno.h>,
// <stddef.h> and <float.h>
#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Pair {
    char tag;
    int64_t value;
};

int main(void) {
    int64_t big = INT64_MAX;
    uint32_t mask = UINT32_MAX;
    printf("int64 %" PRId64 ", uint32 %" PRIu32 ", hex %" PRIx64 "\n", big, mask, (int64_t)255);
    printf("int %d..%d, uchar %d, long %ld\n", INT_MIN, INT_MAX, UCHAR_MAX, LONG_MIN);
    printf("sizes %zu %zu %zu %zu\n", sizeof(int8_t), sizeof(int16_t), sizeof(intptr_t), sizeof(size_t));
    printf("offsetof %zu, size %zu\n", offsetof(struct Pair, value), sizeof(struct Pair));
    printf("float %d %d %g\n", FLT_DIG, DBL_MANT_DIG, DBL_EPSILON);

    char *end = NULL;
    long parsed = strtol("  -1234xyz", &end, 10);
    printf("strtol %ld rest '%s', atoi %d, abs %d, labs %ld\n", parsed, end, atoi("77"), abs(-5), labs(-6L));

    errno = 0;
    strtol("99999999999999999999", NULL, 10);
    printf("overflow sets ERANGE: %d\n", errno == ERANGE);

    // Passing `buf` to a `char *` parameter (memset, snprintf) would move it, so it is
    // filled by indexing; `strlen` takes a `const char *` and only borrows it
    char *buf = malloc(32);
    if (!buf) return 1;
    for (int i = 0; i < 26; i += 1) buf[i] = (char)('a' + i);
    buf[26] = '\0';
    printf("%s (%zu chars)\n", buf, strlen(buf));
    free(buf);

    char stack[32];
    memset(stack, '-', sizeof(stack));
    snprintf(stack, sizeof(stack), "%s:%d", "stack", 7);
    puts(stack);

    int *nums = calloc(4, sizeof(int));
    if (!nums) return 1;
    for (int i = 0; i < 4; i += 1) nums[i] = (i + 1) * 10;
    printf("calloc sum %d\n", nums[0] + nums[1] + nums[2] + nums[3]);
    free(nums);
    return EXIT_SUCCESS;
}
