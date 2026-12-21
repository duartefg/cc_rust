// expect-error: `#else` after `#else`
// expect-error: `#endif` without `#if`
#if 1
#else
#else
#endif
#endif

int main(void) {
    return 0;
}
