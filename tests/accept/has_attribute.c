// expect-exit: 42
// `__has_attribute` answers 1 for the attributes cc_rust honors or may ignore safely, and 0
// for those it refuses or cannot ignore without changing what the program does, which gcc
// has: so that headers choose their fallbacks. `__has_feature` and `__has_extension` tell
// the C11 features, which glibc asks about `_Generic`.
#if !__has_attribute(packed) || !__has_attribute(__aligned__) || !__has_attribute(nonnull) || \
    !__has_attribute(fallthrough) || !__has_attribute(__format__)
#  error "missing attribute"
#endif
#if __has_attribute(cleanup) || __has_attribute(__vector_size__) || __has_attribute(ifunc) || \
    __has_attribute(no_such_attribute)
#  error "attribute that is not honored"
#endif
#if !__has_attribute(constructor) || !__has_attribute(__destructor__) || !__has_attribute(transparent_union) || \
    !__has_attribute(weak) || !__has_attribute(section) || !__has_attribute(__alias__)
#  error "honored attribute"
#endif
#if !__has_extension(c_generic_selections) || !__has_feature(c_static_assert) || __has_feature(address_sanitizer)
#  error "features"
#endif
#if !__has_builtin(__builtin_popcountll) || !__has_builtin(__builtin_nanf) || __has_builtin(__builtin_nanl)
#  error "built-ins"
#endif
int main(void) { return 42; }
