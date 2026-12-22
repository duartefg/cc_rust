// expect-exit: 42
// cc_rust claims to be GCC 4.2.1, as clang does: what headers test before using GNU
// extensions, such as glibc's `__GNUC_PREREQ`
#include <features.h>

#if !defined __GNUC__ || __GNUC__ != 4 || __GNUC_MINOR__ != 2 || __GNUC_PATCHLEVEL__ != 1
#  error "wrong GCC version"
#endif
#if !__GNUC_PREREQ (4, 2) || __GNUC_PREREQ (4, 3)
#  error "wrong __GNUC_PREREQ"
#endif

int main(void) {
    return __GNUC__ * 10 + __GNUC_MINOR__;
}
