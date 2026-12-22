// `__attribute__((weak))`: a definition that another file's may replace, as a test
// framework's default `setUp`, and declarations of symbols that may be missing, whose
// addresses are then null
#include <stdio.h>

__attribute__((weak)) void set_up(void) {
    puts("default set_up");
}

int counter __attribute__((weak)) = 5;

// Not defined anywhere: both addresses are null
extern void optional_hook(int) __attribute__((weak));
extern int optional_value __attribute__((weak));

__attribute__((__weak__)) int twice(int n);
int twice(int n) {
    return 2 * n;
}

int main(void) {
    set_up();
    counter++;
    printf("counter %d, twice %d\n", counter, twice(21));
    void (*hook)(int) = optional_hook;
    if (hook) hook(1);
    else puts("no hook");
    int *value = &optional_value;
    printf("value %s\n", value ? "present" : "missing");
    return 0;
}
