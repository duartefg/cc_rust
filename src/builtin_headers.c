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
