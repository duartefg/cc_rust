// The headers that come with the compiler rather than with the C library: glibc expects
// the compiler to provide these (gcc and clang ship their own). They are searched after
// the -I directories and before the system ones.
#include "pp.h"
#include <string.h>

static const char STDDEF_H[] =
    "/* cc_rust <stddef.h>. glibc headers include it with __need_size_t (and so on)\n"
    "   defined, asking for one definition only. */\n"
    "#if !defined __need_size_t && !defined __need_ptrdiff_t && !defined __need_wchar_t \\\n"
    "    && !defined __need_wint_t && !defined __need_NULL\n"
    "#define __cc_stddef_all\n"
    "#endif\n"
    "\n"
    "#if (defined __cc_stddef_all || defined __need_size_t) && !defined __cc_size_t\n"
    "#define __cc_size_t\n"
    "typedef __SIZE_TYPE__ size_t;\n"
    "#endif\n"
    "#if (defined __cc_stddef_all || defined __need_ptrdiff_t) && !defined __cc_ptrdiff_t\n"
    "#define __cc_ptrdiff_t\n"
    "typedef __PTRDIFF_TYPE__ ptrdiff_t;\n"
    "#endif\n"
    "#if (defined __cc_stddef_all || defined __need_wchar_t) && !defined __cc_wchar_t\n"
    "#define __cc_wchar_t\n"
    "typedef __WCHAR_TYPE__ wchar_t;\n"
    "#endif\n"
    "#if defined __need_wint_t && !defined __cc_wint_t\n"
    "#define __cc_wint_t\n"
    "typedef __WINT_TYPE__ wint_t;\n"
    "#endif\n"
    "#if defined __cc_stddef_all || defined __need_NULL\n"
    "#undef NULL\n"
    "#define NULL ((void *)0)\n"
    "#endif\n"
    "#ifdef __cc_stddef_all\n"
    "#ifndef offsetof\n"
    "#define offsetof(type, member) __builtin_offsetof(type, member)\n"
    "#endif\n"
    "#endif\n"
    "/* max_align_t is missing: it needs `long double`, which cc_rust lacks */\n"
    "\n"
    "#undef __cc_stddef_all\n"
    "#undef __need_size_t\n"
    "#undef __need_ptrdiff_t\n"
    "#undef __need_wchar_t\n"
    "#undef __need_wint_t\n"
    "#undef __need_NULL\n";

static const char STDARG_H[] =
    "/* cc_rust <stdarg.h>: va_list, va_start, va_arg, va_end and va_copy are built into\n"
    "   the compiler. glibc's <stdio.h> asks for __gnuc_va_list with __need___va_list. */\n"
    "#ifndef __GNUC_VA_LIST\n"
    "#define __GNUC_VA_LIST\n"
    "typedef __builtin_va_list __gnuc_va_list;\n"
    "#endif\n"
    "#undef __need___va_list\n";

static const char STDBOOL_H[] =
    "/* cc_rust <stdbool.h> */\n"
    "#ifndef __bool_true_false_are_defined\n"
    "#define bool _Bool\n"
    "#define true 1\n"
    "#define false 0\n"
    "#define __bool_true_false_are_defined 1\n"
    "#endif\n";

static const char STDNORETURN_H[] =
    "/* cc_rust <stdnoreturn.h> */\n"
    "#ifndef noreturn\n"
    "#define noreturn _Noreturn\n"
    "#endif\n";

static const char ISO646_H[] =
    "/* cc_rust <iso646.h> */\n"
    "#ifndef __cc_iso646_h\n"
    "#define __cc_iso646_h\n"
    "#define and &&\n"
    "#define and_eq &=\n"
    "#define bitand &\n"
    "#define bitor |\n"
    "#define compl ~\n"
    "#define not !\n"
    "#define not_eq !=\n"
    "#define or ||\n"
    "#define or_eq |=\n"
    "#define xor ^\n"
    "#define xor_eq ^=\n"
    "#endif\n";

// The values are gcc's for x86-64
static const char FLOAT_H[] =
    "/* cc_rust <float.h> */\n"
    "#ifndef __cc_float_h\n"
    "#define __cc_float_h\n"
    "#define FLT_RADIX 2\n"
    "#define FLT_ROUNDS 1\n"
    "#define FLT_EVAL_METHOD 0\n"
    "#define DECIMAL_DIG 21\n"
    "\n"
    "#define FLT_MANT_DIG 24\n"
    "#define FLT_DIG 6\n"
    "#define FLT_DECIMAL_DIG 9\n"
    "#define FLT_MIN_EXP (-125)\n"
    "#define FLT_MIN_10_EXP (-37)\n"
    "#define FLT_MAX_EXP 128\n"
    "#define FLT_MAX_10_EXP 38\n"
    "#define FLT_MAX 3.40282346638528859812e+38F\n"
    "#define FLT_MIN 1.17549435082228750797e-38F\n"
    "#define FLT_EPSILON 1.19209289550781250000e-7F\n"
    "#define FLT_TRUE_MIN 1.40129846432481707092e-45F\n"
    "#define FLT_HAS_SUBNORM 1\n"
    "\n"
    "#define DBL_MANT_DIG 53\n"
    "#define DBL_DIG 15\n"
    "#define DBL_DECIMAL_DIG 17\n"
    "#define DBL_MIN_EXP (-1021)\n"
    "#define DBL_MIN_10_EXP (-307)\n"
    "#define DBL_MAX_EXP 1024\n"
    "#define DBL_MAX_10_EXP 308\n"
    "#define DBL_MAX 1.79769313486231570815e+308\n"
    "#define DBL_MIN 2.22507385850720138309e-308\n"
    "#define DBL_EPSILON 2.22044604925031308085e-16\n"
    "#define DBL_TRUE_MIN 4.94065645841246544177e-324\n"
    "#define DBL_HAS_SUBNORM 1\n"
    "\n"
    "#define LDBL_MANT_DIG 64\n"
    "#define LDBL_DIG 18\n"
    "#define LDBL_DECIMAL_DIG 21\n"
    "#define LDBL_MIN_EXP (-16381)\n"
    "#define LDBL_MIN_10_EXP (-4931)\n"
    "#define LDBL_MAX_EXP 16384\n"
    "#define LDBL_MAX_10_EXP 4932\n"
    "#define LDBL_MAX 1.18973149535723176502e+4932L\n"
    "#define LDBL_MIN 3.36210314311209350626e-4932L\n"
    "#define LDBL_EPSILON 1.08420217248550443401e-19L\n"
    "#define LDBL_TRUE_MIN 3.64519953188247460253e-4951L\n"
    "#define LDBL_HAS_SUBNORM 1\n"
    "#endif\n";

// <stdatomic.h>, made of gcc's atomic built-ins. As in gcc, adding to an atomic pointer
// counts bytes. Order 5 is __ATOMIC_SEQ_CST.
static const char STDATOMIC_H[] =
    "#ifndef _STDATOMIC_H\n"
    "#define _STDATOMIC_H\n"
    "typedef enum {\n"
    "    memory_order_relaxed = __ATOMIC_RELAXED, memory_order_consume = __ATOMIC_CONSUME,\n"
    "    memory_order_acquire = __ATOMIC_ACQUIRE, memory_order_release = __ATOMIC_RELEASE,\n"
    "    memory_order_acq_rel = __ATOMIC_ACQ_REL, memory_order_seq_cst = __ATOMIC_SEQ_CST\n"
    "} memory_order;\n"
    "#define __A(N, T) typedef _Atomic T atomic_##N;\n"
    "__A(bool, _Bool) __A(char, char) __A(schar, signed char) __A(uchar, unsigned char) __A(short, short)\n"
    "__A(ushort, unsigned short) __A(int, int) __A(uint, unsigned int) __A(long, long)\n"
    "__A(ulong, unsigned long) __A(llong, long long) __A(ullong, unsigned long long)\n"
    "__A(char16_t, unsigned short) __A(char32_t, unsigned int) __A(wchar_t, int)\n"
    "__A(int_least8_t, signed char) __A(uint_least8_t, unsigned char) __A(int_least16_t, short)\n"
    "__A(uint_least16_t, unsigned short) __A(int_least32_t, int) __A(uint_least32_t, unsigned int)\n"
    "__A(int_least64_t, long) __A(uint_least64_t, unsigned long) __A(int_fast8_t, signed char)\n"
    "__A(uint_fast8_t, unsigned char) __A(int_fast16_t, long) __A(uint_fast16_t, unsigned long)\n"
    "__A(int_fast32_t, long) __A(uint_fast32_t, unsigned long) __A(int_fast64_t, long)\n"
    "__A(uint_fast64_t, unsigned long) __A(intptr_t, long) __A(uintptr_t, unsigned long)\n"
    "__A(size_t, unsigned long) __A(ptrdiff_t, long) __A(intmax_t, long) __A(uintmax_t, unsigned long)\n"
    "#undef __A\n"
    "#define ATOMIC_VAR_INIT(VALUE) (VALUE)\n"
    "#define atomic_init(PTR, VAL) __atomic_store_n((PTR), (VAL), __ATOMIC_RELAXED)\n"
    "#define kill_dependency(Y) (Y)\n"
    "#define atomic_thread_fence(MO) __atomic_thread_fence(MO)\n"
    "#define atomic_signal_fence(MO) __atomic_signal_fence(MO)\n"
    "#define atomic_is_lock_free(OBJ) __atomic_is_lock_free(sizeof(*(OBJ)), (OBJ))\n"
    "#define ATOMIC_BOOL_LOCK_FREE 2\n"
    "#define ATOMIC_CHAR_LOCK_FREE 2\n"
    "#define ATOMIC_CHAR16_T_LOCK_FREE 2\n"
    "#define ATOMIC_CHAR32_T_LOCK_FREE 2\n"
    "#define ATOMIC_WCHAR_T_LOCK_FREE 2\n"
    "#define ATOMIC_SHORT_LOCK_FREE 2\n"
    "#define ATOMIC_INT_LOCK_FREE 2\n"
    "#define ATOMIC_LONG_LOCK_FREE 2\n"
    "#define ATOMIC_LLONG_LOCK_FREE 2\n"
    "#define ATOMIC_POINTER_LOCK_FREE 2\n"
    "#define atomic_store_explicit(P, V, M) __atomic_store_n((P), (V), (M))\n"
    "#define atomic_store(P, V) atomic_store_explicit(P, V, 5)\n"
    "#define atomic_load_explicit(P, M) __atomic_load_n((P), (M))\n"
    "#define atomic_load(P) atomic_load_explicit(P, 5)\n"
    "#define atomic_exchange_explicit(P, V, M) __atomic_exchange_n((P), (V), (M))\n"
    "#define atomic_exchange(P, V) atomic_exchange_explicit(P, V, 5)\n"
    "#define atomic_compare_exchange_strong_explicit(P, V, D, S, F) __atomic_compare_exchange_n((P), (V), (D), 0, (S), (F))\n"
    "#define atomic_compare_exchange_strong(P, V, D) atomic_compare_exchange_strong_explicit(P, V, D, 5, 5)\n"
    "#define atomic_compare_exchange_weak_explicit(P, V, D, S, F) __atomic_compare_exchange_n((P), (V), (D), 1, (S), (F))\n"
    "#define atomic_compare_exchange_weak(P, V, D) atomic_compare_exchange_weak_explicit(P, V, D, 5, 5)\n"
    "#define atomic_fetch_add_explicit(P, V, M) __atomic_fetch_add((P), (V), (M))\n"
    "#define atomic_fetch_add(P, V) atomic_fetch_add_explicit(P, V, 5)\n"
    "#define atomic_fetch_sub_explicit(P, V, M) __atomic_fetch_sub((P), (V), (M))\n"
    "#define atomic_fetch_sub(P, V) atomic_fetch_sub_explicit(P, V, 5)\n"
    "#define atomic_fetch_or_explicit(P, V, M) __atomic_fetch_or((P), (V), (M))\n"
    "#define atomic_fetch_or(P, V) atomic_fetch_or_explicit(P, V, 5)\n"
    "#define atomic_fetch_xor_explicit(P, V, M) __atomic_fetch_xor((P), (V), (M))\n"
    "#define atomic_fetch_xor(P, V) atomic_fetch_xor_explicit(P, V, 5)\n"
    "#define atomic_fetch_and_explicit(P, V, M) __atomic_fetch_and((P), (V), (M))\n"
    "#define atomic_fetch_and(P, V) atomic_fetch_and_explicit(P, V, 5)\n"
    "typedef struct { unsigned char __val; } atomic_flag;\n"
    "#define ATOMIC_FLAG_INIT { 0 }\n"
    "#define atomic_flag_test_and_set_explicit(P, M) __atomic_test_and_set((P), (M))\n"
    "#define atomic_flag_test_and_set(P) atomic_flag_test_and_set_explicit(P, 5)\n"
    "#define atomic_flag_clear_explicit(P, M) __atomic_clear((P), (M))\n"
    "#define atomic_flag_clear(P) atomic_flag_clear_explicit(P, 5)\n"
    "#endif\n";

static const char STDALIGN_H[] =
    "/* cc_rust <stdalign.h> */\n"
    "#ifndef __alignas_is_defined\n"
    "#define alignas _Alignas\n"
    "#define alignof _Alignof\n"
    "#define __alignas_is_defined 1\n"
    "#define __alignof_is_defined 1\n"
    "#endif\n";

static const struct {
    const char *name;
    const char *text;
} BUILTIN_HEADERS[] = {
    { "stdalign.h", STDALIGN_H },
    { "stdatomic.h", STDATOMIC_H },
    { "stddef.h", STDDEF_H },
    { "stdarg.h", STDARG_H },
    { "stdbool.h", STDBOOL_H },
    { "stdnoreturn.h", STDNORETURN_H },
    { "iso646.h", ISO646_H },
    { "float.h", FLOAT_H },
};

const char *builtin_header(const char *name) {
    for (size_t i = 0; i < sizeof(BUILTIN_HEADERS) / sizeof(BUILTIN_HEADERS[0]); i++) {
        if (strcmp(BUILTIN_HEADERS[i].name, name) == 0) return BUILTIN_HEADERS[i].text;
    }
    return NULL;
}
