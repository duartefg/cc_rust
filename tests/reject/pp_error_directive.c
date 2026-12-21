// expect-error: #error "this platform is not supported"
#ifndef __x86_64__
#error "x86-64 only"
#endif
#if __SIZEOF_POINTER__ == 8
#error "this platform is not supported"
#endif

int main(void) {
    return 0;
}
