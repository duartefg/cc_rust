// expect-error: `hidden` cannot be both `static` and `weak`
// expect-error: `local_count` cannot be both `static` and `weak`
// `weak` is for symbols other files see: not for `static` ones
__attribute__((weak)) static int hidden(void) {
    return 1;
}

static int local_count;
extern int local_count __attribute__((weak));

int main(void) {
    return hidden() + local_count;
}
