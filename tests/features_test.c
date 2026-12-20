#define USE_FAST_PATH
#ifndef BUFFER_SIZE
#define BUFFER_SIZE 6
#endif

typedef int i32;
typedef int *IntPtr;

int printf(const char *fmt, i32 a, i32 b);

i32 sum_array(IntPtr data, i32 len) {
    i32 acc = 0;
    for (i32 i = 0; i < len; i++) {
        if (data[i] < 0) {
            acc -= data[i];
        } else if (data[i] == 0) {
            acc += 100;
        } else {
            acc += data[i];
        }
    }
    return acc;
}

int main(void) {
    i32 nums[BUFFER_SIZE];
    for (i32 i = 0; i < BUFFER_SIZE; i++) {
#ifdef USE_FAST_PATH
        nums[i] = i * 10;
#else
        nums[i] = 1;
#endif
    }
    nums[2] = -5;

    i32 total = sum_array(nums, BUFFER_SIZE);
    printf("Array length = %d, Total = %d\n", BUFFER_SIZE, total);
    return 0;
}
