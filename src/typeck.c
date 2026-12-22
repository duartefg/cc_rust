#include "hir.h"
#include "pp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

// ============================================================================
// 1. SCOPED SYMBOL TABLE, TYPEDEFS & TYPE CHECKER STATE
// ============================================================================

typedef enum {
    SYM_VAR,
    SYM_FUNC,
    SYM_ENUMERATOR
} SymbolKind;

typedef struct {
    InternedStr name;
    SymbolKind kind;
    HirType *type;
    uint32_t local_id;
    HirFunction *func_def; // For SYM_FUNC: its first declaration, which calls use
    bool is_defined;       // SYM_FUNC: a definition (with a body) was seen
    bool is_global;        // SYM_VAR declared at file scope, or a `static` local
    bool is_thread_local;  // A global with one copy per thread
    InternedStr link_name; // Of a global variable: its symbol
    long long enum_val;    // SYM_ENUMERATOR: the value's bits
    bool is_alias;         // `alias("target")`: it names the target's function or variable
    Span span;
} Symbol;

// An `alias` declaration, checked once the file's definitions are known
typedef struct {
    InternedStr name, link_name, target;
    Span span;
    bool is_function, is_static, is_weak, is_resolved;
} PendingAlias;

typedef struct Scope {
    struct Scope *parent;
    Symbol *symbols;
    int count;
    int capacity;
    size_t typedef_mark;   // Where its typedefs start in `typedefs`; they go when it ends
    size_t tag_mark;       // The same for its struct tags in `tags`
} Scope;

typedef struct {
    InternedStr alias;
    HirType *target;        // Resolved when declared (checks it, and fixed built-ins)
    const AstType *ast;     // Re-resolved on each use, so struct sizes are final
    AstAttr *attrs;
    bool was_incomplete;    // Names a struct that was defined later, or not at all
    Span span;
} TypedefEntry;

typedef struct {
    InternedStr name;
    Span span;           // Of its definition, or else of the first `goto`
    bool is_defined;
    InternedStr symbol;  // Once `&&name` takes its address: the assembly label it gets
} Label;

typedef struct {
    Arena *arena;
    StringInterner *interner;
    DiagEngine *diag;

    // Builtin singleton types
    HirType *ty_error;
    HirType *ty_void;
    HirType *ty_bool;
    HirType *ty_char;
    HirType *ty_uchar;
    HirType *ty_short;
    HirType *ty_ushort;
    HirType *ty_int;
    HirType *ty_uint;
    HirType *ty_long;
    HirType *ty_ulong;
    HirType *ty_schar;       // `signed char`, `long long`: see HirType.is_twin
    HirType *ty_llong;
    HirType *ty_ullong;
    HirType *ty_float;
    HirType *ty_double;
    HirType *ty_long_double;
    HirType *ty_float128;
    HirType *ty_int128[2];   // `__int128`, `unsigned __int128`
    HirType *ty_complex[3];   // `float _Complex`, `double _Complex`, `long double _Complex`, made on first use
    HirStructDef *va_tag;    // Built-in `struct __va_list_tag` (System V AMD64 layout)

    // Registered structs
    ArenaVec structs;    // HirStructDef *: all of them, for the module
    ArenaVec tags;       // HirStructDef *: the struct and union tags in scope, innermost last
    bool file_tags_only; // Tags in blocks are not seen: resolving a file-scope typedef

    // Registered typedefs
    ArenaVec typedefs;   // TypedefEntry

    ArenaVec globals;    // HirGlobal
    ArenaVec aliases;    // PendingAlias
    ArenaVec hir_aliases;   // HirAlias, for the module

    // Lexical scopes
    Scope *current_scope;

    // Current function & control-flow nesting context
    HirFunction *current_func;
    Span computed_goto_span;   // Of the first `goto *p;` in the function, or line 0
    uint32_t next_local_id;
    int loop_depth;
    int switch_depth;
    int static_count;    // `static` locals so far, to name their symbols
    int in_dead_code;    // In the arm that a constant `?:` does not take
    ArenaVec labels;     // Label, of the current function

    // While file-scope types are resolved, before the global variables are known: what
    // `typeof(x)` finds is the last of these declarations of `x`
    const AstTranslationUnit *early_unit;
    int early_count;
} TypeChecker;

// The value of a constant expression
typedef struct {
    bool is_float;
    bool is_complex;   // Also is_float: `f` is the real part, and `im` the imaginary one
    bool is_long;      // Also is_float: a `long double`, in `ld`, and rounded to `double` in `f`
    long long i;
    double f;
    double im;
    long double ld;
} ConstVal;

static bool eval_const(const HirExpr *e, ConstVal *out, const char **why);

// `v`, of type `ty`, in full precision: a `long double`, or one converted to it exactly
static long double const_as_long(ConstVal v, const HirType *ty) {
    if (v.is_long) return v.ld;
    if (v.is_float) return v.f;
    if (ty && ty->kind == HIR_TY_LONG && ty->is_unsigned) return (long double)(unsigned long long)v.i;
    return (long double)v.i;
}

static ConstVal long_const(long double v) {
    return (ConstVal){ .is_float = true, .is_long = true, .ld = v, .f = (double)v };
}

// Whether constant `v` is nonzero, as a condition
static bool const_is_true(ConstVal v) {
    return v.is_long ? v.ld != 0 : v.is_float ? v.f != 0.0 : v.i != 0;
}

static bool eval_address(const HirExpr *e, InternedStr *symbol, long long *addend);
static HirExpr *check_expr(TypeChecker *tc, const AstExpr *expr);
static bool eval_int_constant(TypeChecker *tc, const AstExpr *e, const char *what, long long *out);
static void define_tag(TypeChecker *tc, const AstDecl *d);

#define MAX_ALIGNMENT (1LL << 28)   // gcc's limit

static size_t align_up_sz(size_t val, size_t align) {
    if (align == 0) return val;
    return (val + (align - 1)) & ~(align - 1);
}

static HirType *make_primitive_type(Arena *arena, HirTypeKind kind, size_t size, size_t align);

// A vector of `count` `elem`s, aligned to its size, as gcc and clang lay it out. (gcc's
// `_Alignof` says 16 for a larger one, but places it at its size in a struct.)
static HirType *vector_of(TypeChecker *tc, HirType *elem, int count) {
    size_t size = elem->size * (size_t)count;
    HirType *v = make_primitive_type(tc->arena, HIR_TY_VECTOR, size, size);
    v->array.elem = elem;
    v->array.length = count;
    return v;
}

static HirType *make_primitive_type(Arena *arena, HirTypeKind kind, size_t size, size_t align) {
    HirType *t = ARENA_NEW(arena, HirType);
    t->kind = kind;
    t->size = size;
    t->align = align;
    return t;
}

static HirType *make_int_type(Arena *arena, HirTypeKind kind, size_t size, bool is_unsigned) {
    HirType *t = make_primitive_type(arena, kind, size, size);
    t->is_unsigned = is_unsigned;
    return t;
}

static HirType *make_pointer_type(Arena *arena, HirType *pointee, bool is_const) {
    HirType *t = ARENA_NEW(arena, HirType);
    t->kind = HIR_TY_POINTER;
    t->is_const = is_const;
    t->size = 8; // 64-bit pointers
    t->align = 8;
    t->pointee = pointee;
    return t;
}

static HirType *make_array_type(Arena *arena, HirType *elem, int length) {
    HirType *t = ARENA_NEW(arena, HirType);
    t->kind = HIR_TY_ARRAY;
    t->size = elem->size * (size_t)(length > 0 ? length : 0);
    t->align = elem->align;
    t->array.elem = elem;
    t->array.length = length;
    return t;
}

static bool types_equal(const HirType *a, const HirType *b);

// `types_equal` for a type inside a function's: `const` behind a pointer counts too. A
// caller lends a `const T *` argument but gives a `T *` away, so a pointer to a function
// must agree with the function about it.
static bool signature_types_equal(const HirType *a, const HirType *b) {
    if (!types_equal(a, b)) return false;
    while (a->kind == HIR_TY_POINTER && b->kind == HIR_TY_POINTER) {
        a = a->pointee;
        b = b->pointee;
        if (a->is_const != b->is_const && a->kind != HIR_TY_ERROR && b->kind != HIR_TY_ERROR) return false;
    }
    return true;
}

static bool types_equal(const HirType *a, const HirType *b) {
    if (!a || !b) return false;
    if (a->kind == HIR_TY_ERROR || b->kind == HIR_TY_ERROR) return true;
    if (a->kind != b->kind) return false;
    if (hir_is_integer(a) || a->kind == HIR_TY_INT128) return a->is_unsigned == b->is_unsigned;
    if (a->kind == HIR_TY_VECTOR) {
        return a->array.length == b->array.length && types_equal(a->array.elem, b->array.elem);
    }
    if (a->kind == HIR_TY_POINTER) return types_equal(a->pointee, b->pointee);
    if (a->kind == HIR_TY_STRUCT) return a->struct_def == b->struct_def;
    if (a->kind == HIR_TY_ARRAY) {
        return a->array.length == b->array.length && types_equal(a->array.elem, b->array.elem);
    }
    if (a->kind == HIR_TY_FUNC) {
        if (a->func.param_count != b->func.param_count || a->func.is_variadic != b->func.is_variadic ||
            !signature_types_equal(a->func.ret, b->func.ret)) {
            return false;
        }
        for (int i = 0; i < a->func.param_count; i++) {
            if (!signature_types_equal(a->func.params[i], b->func.params[i])) return false;
        }
    }
    return true;
}

// Whether `_Generic` takes them for the same type: here `long long` is not `long`, and
// `const` counts behind a pointer
static bool same_generic_type(const HirType *a, const HirType *b) {
    if (a->kind != b->kind || a->is_const != b->is_const || a->is_twin != b->is_twin) return false;
    if (a->kind == HIR_TY_POINTER) return same_generic_type(a->pointee, b->pointee);
    if (a->kind == HIR_TY_ARRAY) {
        return a->array.length == b->array.length && same_generic_type(a->array.elem, b->array.elem);
    }
    if (a->kind == HIR_TY_FUNC) {
        if (!types_equal(a, b) || !same_generic_type(a->func.ret, b->func.ret)) return false;
        for (int i = 0; i < a->func.param_count; i++) {
            if (!same_generic_type(a->func.params[i], b->func.params[i])) return false;
        }
        return true;
    }
    return types_equal(a, b);
}

static bool is_integer_type(const HirType *t) {
    return hir_is_integer(t);
}

static bool is_float_type(const HirType *t) {
    return t->kind == HIR_TY_FLOAT || t->kind == HIR_TY_DOUBLE || t->kind == HIR_TY_LONG_DOUBLE;
}

static bool is_long_double(const HirType *t) {
    return t && t->kind == HIR_TY_LONG_DOUBLE;
}

// A pointer, or an array, which becomes one
static bool is_address_type(const HirType *t) {
    return t->kind == HIR_TY_POINTER || t->kind == HIR_TY_ARRAY;
}

// What a value of address type `t` points to
static const HirType *pointed_type(const HirType *t) {
    return t->kind == HIR_TY_ARRAY ? t->array.elem : t->pointee;
}

// `__int128`, signed or not. It takes part in arithmetic, conversions and comparisons, but
// is not an integer type to the rest of the checks: no `switch`, index, bit-field or
// constant expression of it. MIR lowers it to two 64-bit halves.
static bool is_wide_int(const HirType *t) {
    return t && t->kind == HIR_TY_INT128;
}

// An integer for the operators that only take integers: `%`, `&`, `<<`, `~`, ...
static bool is_int_operand(const HirType *t) {
    return is_integer_type(t) || is_wide_int(t);
}

static bool is_numeric_type(const HirType *t) {
    return is_integer_type(t) || is_float_type(t) || is_wide_int(t);
}

// `T _Complex` is a struct of two `T`s, the real and the imaginary part, which is how it is
// laid out and passed to functions. Arithmetic on it is lowered to arithmetic on the parts.
static bool is_complex_type(const HirType *t) {
    return t && t->kind == HIR_TY_STRUCT && t->struct_def && t->struct_def->is_complex;
}

// The type of each part of complex type `t`
static HirType *complex_elem(const HirType *t) {
    return t->struct_def->fields[0].type;
}

// Integers, floating and complex numbers
static bool is_arith_type(const HirType *t) {
    return is_numeric_type(t) || is_complex_type(t);
}

// The complex type whose parts are of floating type `elem`
static HirType *complex_of(TypeChecker *tc, const HirType *elem) {
    static const char *const names[3] = { "float _Complex", "double _Complex", "long double _Complex" };
    int k = elem->kind == HIR_TY_FLOAT ? 0 : elem->kind == HIR_TY_DOUBLE ? 1 : 2;
    if (tc->ty_complex[k]) return tc->ty_complex[k];
    HirType *part = k == 0 ? tc->ty_float : k == 1 ? tc->ty_double : tc->ty_long_double;
    HirStructDef *def = ARENA_NEW(tc->arena, HirStructDef);
    def->name = intern_cstr(tc->interner, names[k]);
    def->fields = ARENA_ARRAY(tc->arena, HirField, 2);
    def->fields[0] = (HirField){ .name = intern_cstr(tc->interner, "__real__"), .type = part };
    def->fields[1] = (HirField){ .name = intern_cstr(tc->interner, "__imag__"), .type = part, .offset = part->size };
    def->field_count = 2;
    def->size = 2 * part->size;
    def->align = part->align;
    def->is_defined = def->is_complete = def->is_complex = true;
    HirType *t = ARENA_NEW(tc->arena, HirType);
    t->kind = HIR_TY_STRUCT;
    t->struct_def = def;
    t->size = def->size;
    t->align = def->align;
    return tc->ty_complex[k] = t;
}

// Same arithmetic type, ignoring qualifiers: no conversion is needed between them
static bool same_arith_type(const HirType *a, const HirType *b) {
    if (is_complex_type(a) || is_complex_type(b)) {
        return is_complex_type(a) && is_complex_type(b) && a->struct_def == b->struct_def;
    }
    return a->kind == b->kind && ((!hir_is_integer(a) && !is_wide_int(a)) || a->is_unsigned == b->is_unsigned);
}

// The integer type of `kind` and signedness
static HirType *int_type_of(TypeChecker *tc, HirTypeKind kind, bool is_unsigned) {
    switch (kind) {
        case HIR_TY_BOOL:  return tc->ty_bool;
        case HIR_TY_CHAR:  return is_unsigned ? tc->ty_uchar : tc->ty_char;
        case HIR_TY_SHORT: return is_unsigned ? tc->ty_ushort : tc->ty_short;
        case HIR_TY_INT:   return is_unsigned ? tc->ty_uint : tc->ty_int;
        default:           return is_unsigned ? tc->ty_ulong : tc->ty_long;
    }
}

// C's integer promotions: types narrower than `int` become `int`, which holds all their
// values (even `unsigned short`'s). Other types are returned unqualified.
static HirType *promote(TypeChecker *tc, const HirType *t) {
    if (!is_integer_type(t)) {
        if (t->kind == HIR_TY_FLOAT) return tc->ty_float;
        if (t->kind == HIR_TY_DOUBLE) return tc->ty_double;
        return (HirType *)t;
    }
    if (t->kind == HIR_TY_BOOL || t->kind == HIR_TY_CHAR || t->kind == HIR_TY_SHORT) return tc->ty_int;
    if (t->is_twin) return t->is_unsigned ? tc->ty_ullong : tc->ty_llong;
    return int_type_of(tc, t->kind, t->is_unsigned);
}

static HirExpr *coerce_numeric(TypeChecker *tc, HirExpr *e, HirType *target);

// The bit-field that `e` is, or whose value it has as an assignment, else NULL
static const HirField *bit_field_of(const HirExpr *e) {
    while (e->kind == HIR_EXPR_ASSIGN || e->kind == HIR_EXPR_COMMA) {
        e = e->kind == HIR_EXPR_ASSIGN ? e->assign.target : e->binary.rhs;
    }
    return e->kind == HIR_EXPR_FIELD && e->field.field->bit_width ? e->field.field : NULL;
}

// The type that arithmetic uses for the value of `e`. A bit-field narrower than `int`
// becomes an `int`, whatever its type, as in gcc.
// The type of a value read from bit-field `f`, or NULL if it is not one that is promoted
static HirType *bit_field_value_type(TypeChecker *tc, const HirField *f) {
    if (!f || f->bit_width > 32) return NULL;
    return f->bit_width == 32 && f->type->is_unsigned ? tc->ty_uint : tc->ty_int;
}

static HirType *value_type(TypeChecker *tc, const HirExpr *e) {
    HirType *promoted = bit_field_value_type(tc, bit_field_of(e));
    return promoted ? promoted : e->type;
}

static HirExpr *promote_bits(TypeChecker *tc, HirExpr *e) {
    return bit_field_of(e) ? coerce_numeric(tc, e, value_type(tc, e)) : e;
}

// C's usual arithmetic conversions (C11 6.3.1.8): double > float, then the promoted
// integer types. Of two integers, the higher rank wins; on equal rank, unsigned wins.
// Every `unsigned int` fits in `long`, so `long` with `unsigned int` is `long`.
static HirType *arith_common_type(TypeChecker *tc, const HirType *a, const HirType *b) {
    if (is_complex_type(a) || is_complex_type(b)) {
        // The complex type of the parts' common type: `float _Complex` with `double` is `double _Complex`
        const HirType *ra = is_complex_type(a) ? complex_elem(a) : a, *rb = is_complex_type(b) ? complex_elem(b) : b;
        if (ra->kind == HIR_TY_LONG_DOUBLE || rb->kind == HIR_TY_LONG_DOUBLE) return complex_of(tc, tc->ty_long_double);
        HirType *r = arith_common_type(tc, ra, rb);
        return complex_of(tc, is_float_type(r) ? r : tc->ty_double);
    }
    if (is_long_double(a) || is_long_double(b)) return tc->ty_long_double;
    if (a->kind == HIR_TY_DOUBLE || b->kind == HIR_TY_DOUBLE) return tc->ty_double;
    if (a->kind == HIR_TY_FLOAT || b->kind == HIR_TY_FLOAT) return tc->ty_float;
    // `__int128` outranks every other integer, and holds all their values
    if (is_wide_int(a) || is_wide_int(b)) {
        return tc->ty_int128[(is_wide_int(a) && a->is_unsigned) || (is_wide_int(b) && b->is_unsigned)];
    }
    HirType *pa = promote(tc, a), *pb = promote(tc, b);
    if (pa->is_twin || pb->is_twin) return pa->is_unsigned && pa->kind == HIR_TY_LONG ? tc->ty_ullong
                                         : pb->is_unsigned && pb->kind == HIR_TY_LONG ? tc->ty_ullong : tc->ty_llong;
    if (pa->kind == pb->kind) return int_type_of(tc, pa->kind, pa->is_unsigned || pb->is_unsigned);
    return pa->kind > pb->kind ? pa : pb;
}

// Wraps `e` in an implicit numeric conversion to `target` when their types differ.
// Literals are converted at compile time instead.
// `z != 0` for a complex `z`, an `__int128` or a `long double`, which is how one is tested as
// a condition; else `e` itself
static HirExpr *truth_value(TypeChecker *tc, HirExpr *e) {
    if (!is_complex_type(e->type) && !is_wide_int(e->type) && !is_long_double(e->type)) return e;
    HirExpr *zero = ARENA_NEW(tc->arena, HirExpr);
    zero->kind = HIR_EXPR_INT_LIT;
    zero->span = e->span;
    zero->type = tc->ty_int;
    HirExpr *test = ARENA_NEW(tc->arena, HirExpr);
    test->kind = HIR_EXPR_BINARY;
    test->span = e->span;
    test->type = tc->ty_int;
    test->binary.op = TOKEN_BANG_EQUAL;
    test->binary.lhs = e;
    test->binary.rhs = coerce_numeric(tc, zero, !is_complex_type(e->type) ? e->type : complex_of(tc, complex_elem(e->type)));
    return test;
}

static HirExpr *coerce_numeric(TypeChecker *tc, HirExpr *e, HirType *target) {
    if (!e || !target || !is_arith_type(e->type) || !is_arith_type(target)) return e;
    if (same_arith_type(e->type, target)) return e;
    if ((is_complex_type(e->type) || is_wide_int(e->type) || is_long_double(e->type)) && target->kind == HIR_TY_BOOL) {
        return coerce_numeric(tc, truth_value(tc, e), target);
    }
    if (is_complex_type(e->type) || is_complex_type(target)) {
        // Part by part; a real number has an imaginary part of 0, and a complex one
        // becomes real by dropping it. MIR lowers this.
        HirExpr *cast = ARENA_NEW(tc->arena, HirExpr);
        cast->kind = HIR_EXPR_CAST;
        cast->span = e->span;
        cast->type = target;
        cast->unary.operand = e;
        return cast;
    }

    if (is_float_type(target) && (e->kind == HIR_EXPR_INT_LIT || e->kind == HIR_EXPR_FLOAT_LIT)) {
        HirExpr *lit = ARENA_NEW(tc->arena, HirExpr);
        lit->kind = HIR_EXPR_FLOAT_LIT;
        lit->span = e->span;
        lit->type = target;
        if (is_long_double(target) || is_long_double(e->type)) {
            // Converted once, from the exact value: an integer of 64 bits fits a `long double`
            long double v = e->kind == HIR_EXPR_INT_LIT
                                ? (e->type->is_unsigned ? (long double)(unsigned long long)e->int_val : (long double)e->int_val)
                                : is_long_double(e->type) ? ld_value(e->ld_val) : (long double)e->float_val;
            if (is_long_double(target))           lit->ld_val = ld_make(v);
            else if (target->kind == HIR_TY_FLOAT) lit->float_val = (float)v;
            else                                   lit->float_val = (double)v;
            return lit;
        }
        if (e->kind == HIR_EXPR_FLOAT_LIT)  lit->float_val = e->float_val;
        else if (e->type->is_unsigned)      lit->float_val = (double)(unsigned long long)e->int_val;
        else                                lit->float_val = (double)e->int_val;
        if (target->kind == HIR_TY_FLOAT) lit->float_val = (float)lit->float_val;
        return lit;
    }
    if (is_integer_type(target) && e->kind == HIR_EXPR_INT_LIT) {
        HirExpr *lit = ARENA_NEW(tc->arena, HirExpr);
        lit->kind = HIR_EXPR_INT_LIT;
        lit->span = e->span;
        lit->type = target;
        lit->int_val = hir_int_normalize(target, (unsigned long long)e->int_val);
        return lit;
    }

    HirExpr *cast = ARENA_NEW(tc->arena, HirExpr);
    cast->kind = HIR_EXPR_CAST;
    cast->span = e->span;
    cast->type = target;
    cast->unary.operand = e;
    return cast;
}

static void format_type_name(const HirType *t, char *buf, size_t cap);

// A pointer whose pointee is `const`: a shared borrow, through which nothing may be written
static bool is_ptr_to_const(const HirType *t) {
    return t && t->kind == HIR_TY_POINTER && t->pointee && t->pointee->is_const;
}

// Converts a checked value to the type of the place it is stored into: numeric
// conversions, plus `T *` -> `const T *` (a shared borrow, marked for the MIR borrow
// checker). Turning `const T *` back into `T *` would let a shared borrow write, so
// it is rejected. A pointer becomes a `_Bool` by comparing it with null.
static HirExpr *coerce_value(TypeChecker *tc, HirExpr *e, HirType *target, Span span) {
    if (!e || !target) return e;
    if (target->kind == HIR_TY_BOOL && e->type && is_address_type(e->type)) {
        HirExpr *null = ARENA_NEW(tc->arena, HirExpr);
        null->kind = HIR_EXPR_INT_LIT;
        null->span = e->span;
        null->type = tc->ty_int;
        HirExpr *test = ARENA_NEW(tc->arena, HirExpr);
        test->kind = HIR_EXPR_BINARY;
        test->span = e->span;
        test->type = tc->ty_int;
        test->binary.op = TOKEN_BANG_EQUAL;
        test->binary.lhs = e;
        test->binary.rhs = null;
        e = test;
    }
    if (target->kind == HIR_TY_POINTER && e->type && e->type->kind == HIR_TY_POINTER) {
        if (is_ptr_to_const(e->type) && !is_ptr_to_const(target)) {
            char tbuf[128], vbuf[128], msg[320];
            format_type_name(target, tbuf, sizeof(tbuf));
            format_type_name(e->type, vbuf, sizeof(vbuf));
            snprintf(msg, sizeof(msg), "cannot convert `%s` to `%s`: this discards `const`", vbuf, tbuf);
            diag_emit(tc->diag, DIAG_ERROR, span, msg,
                      "a shared (`const`) borrow cannot become a mutable one");
            return e;
        }
        if (is_ptr_to_const(target) && !is_ptr_to_const(e->type)) {
            if (e->kind == HIR_EXPR_ADDR_OF || e->kind == HIR_EXPR_INT_LIT) {
                e->type = target;  // `&x` stored as `const T *` is itself a shared borrow; `NULL` stays null
                return e;
            }
            HirExpr *cast = ARENA_NEW(tc->arena, HirExpr);
            cast->kind = HIR_EXPR_CAST;
            cast->span = e->span;
            cast->type = target;
            cast->unary.operand = e;
            return cast;
        }
        return e;
    }
    return coerce_numeric(tc, e, target);
}

// `va_list` is `struct __va_list_tag[1]`; as a parameter it is adjusted to a pointer
static bool is_va_list_type(const TypeChecker *tc, const HirType *t) {
    if (!t) return false;
    const HirType *elem = t->kind == HIR_TY_ARRAY ? t->array.elem
                        : t->kind == HIR_TY_POINTER ? t->pointee : NULL;
    return elem && elem->kind == HIR_TY_STRUCT && elem->struct_def == tc->va_tag;
}

// Operators defined only on integer operands: `%`, bitwise `& | ^`, and shifts
static bool is_integer_only_op(TokenType op) {
    return op == TOKEN_PERCENT || op == TOKEN_AMPERSAND || op == TOKEN_PIPE ||
           op == TOKEN_CARET || op == TOKEN_LSHIFT || op == TOKEN_RSHIFT;
}

// Maps a compound assignment token (`+=`, `<<=`, ...) to its binary operator
static TokenType compound_assign_binop(TokenType op) {
    switch (op) {
        case TOKEN_PLUS_EQUAL:    return TOKEN_PLUS;
        case TOKEN_MINUS_EQUAL:   return TOKEN_MINUS;
        case TOKEN_STAR_EQUAL:    return TOKEN_STAR;
        case TOKEN_SLASH_EQUAL:   return TOKEN_SLASH;
        case TOKEN_PERCENT_EQUAL: return TOKEN_PERCENT;
        case TOKEN_AMP_EQUAL:     return TOKEN_AMPERSAND;
        case TOKEN_PIPE_EQUAL:    return TOKEN_PIPE;
        case TOKEN_CARET_EQUAL:   return TOKEN_CARET;
        case TOKEN_LSHIFT_EQUAL:  return TOKEN_LSHIFT;
        case TOKEN_RSHIFT_EQUAL:  return TOKEN_RSHIFT;
        default:                  return TOKEN_ERROR;
    }
}

static bool is_func_ptr(const HirType *t) {
    return t && t->kind == HIR_TY_POINTER && t->pointee->kind == HIR_TY_FUNC;
}

static void format_type_name_unqual(const HirType *t, char *buf, size_t cap);

static void format_type_name(const HirType *t, char *buf, size_t cap) {
    if (t && t->is_const && t->kind != HIR_TY_ERROR) {
        char inner[160];
        format_type_name_unqual(t, inner, sizeof(inner));
        if (t->kind == HIR_TY_POINTER) snprintf(buf, cap, "%s const", inner);
        else                           snprintf(buf, cap, "const %s", inner);
        return;
    }
    format_type_name_unqual(t, buf, cap);
}

static void format_type_name_unqual(const HirType *t, char *buf, size_t cap) {
    if (!t) { snprintf(buf, cap, "<unknown>"); return; }
    switch (t->kind) {
        case HIR_TY_ERROR:  snprintf(buf, cap, "<error>"); break;
        case HIR_TY_VOID:   snprintf(buf, cap, "void"); break;
        case HIR_TY_BOOL:   snprintf(buf, cap, "_Bool"); break;
        case HIR_TY_CHAR:   snprintf(buf, cap, "%schar", t->is_unsigned ? "unsigned " : t->is_twin ? "signed " : ""); break;
        case HIR_TY_SHORT:  snprintf(buf, cap, "%sshort", t->is_unsigned ? "unsigned " : ""); break;
        case HIR_TY_INT:    snprintf(buf, cap, "%sint", t->is_unsigned ? "unsigned " : ""); break;
        case HIR_TY_LONG:   snprintf(buf, cap, "%slong%s", t->is_unsigned ? "unsigned " : "", t->is_twin ? " long" : ""); break;
        case HIR_TY_FLOAT:  snprintf(buf, cap, "float"); break;
        case HIR_TY_DOUBLE: snprintf(buf, cap, "double"); break;
        case HIR_TY_LONG_DOUBLE: snprintf(buf, cap, "long double"); break;
        case HIR_TY_FLOAT128: snprintf(buf, cap, "__float128"); break;
        case HIR_TY_INT128: snprintf(buf, cap, "%s__int128", t->is_unsigned ? "unsigned " : ""); break;
        case HIR_TY_VECTOR: {   // As gcc writes it
            char elem[96];
            format_type_name(t->array.elem, elem, sizeof(elem));
            snprintf(buf, cap, "__vector(%d) %s", t->array.length, elem);
            break;
        }
        case HIR_TY_STRUCT:
            if (t->struct_def->is_anonymous || t->struct_def->is_complex) snprintf(buf, cap, "%s", t->struct_def->name);
            else if (t->struct_def->in_block)   // Tell it from an outer one of that name
                snprintf(buf, cap, "%s %s (line %d)", t->struct_def->is_union ? "union" : "struct", t->struct_def->name,
                         t->struct_def->span.line);
            else snprintf(buf, cap, "%s %s", t->struct_def->is_union ? "union" : "struct", t->struct_def->name);
            break;
        case HIR_TY_FUNC:
        case HIR_TY_POINTER: {
            // A function type prints as C writes it: `int (*)(char*, int)` for a pointer
            const HirType *fn = t->kind == HIR_TY_FUNC ? t
                              : t->pointee && t->pointee->kind == HIR_TY_FUNC ? t->pointee : NULL;
            if (!fn) {
                char inner[128];
                format_type_name(t->pointee, inner, sizeof(inner));
                snprintf(buf, cap, "%s*", inner);
                break;
            }
            char ret[128], params[256] = "";
            size_t len = 0;
            format_type_name(fn->func.ret, ret, sizeof(ret));
            for (int i = 0; i < fn->func.param_count && len < sizeof(params); i++) {
                char one[128];
                format_type_name(fn->func.params[i], one, sizeof(one));
                len += (size_t)snprintf(params + len, sizeof(params) - len, "%s%s", i ? ", " : "", one);
            }
            if (fn->func.is_variadic && len < sizeof(params)) {
                snprintf(params + len, sizeof(params) - len, "%s...", fn->func.param_count ? ", " : "");
            } else if (fn->func.param_count == 0) {
                snprintf(params, sizeof(params), "void");
            }
            // A returned function pointer wraps around it: `int (*(*)(char))(int)`
            const char *name_at = is_func_ptr(fn->func.ret) ? strstr(ret, "(*)") : NULL;
            if (name_at) {
                const char *rest = name_at + 2;
                snprintf(buf, cap, "%.*s%s(%s)%s", (int)(rest - ret), ret, t == fn ? "" : "(*)", params, rest);
            } else {
                snprintf(buf, cap, "%s %s(%s)", ret, t == fn ? "" : "(*)", params);
            }
            break;
        }
        case HIR_TY_ARRAY: {
            char inner[128];
            format_type_name(t->array.elem, inner, sizeof(inner));
            if (t->array.length == 0) snprintf(buf, cap, "%s[]", inner);
            else                      snprintf(buf, cap, "%s[%d]", inner, t->array.length);
            break;
        }
    }
}

// ============================================================================
// 2. SCOPE, SYMBOL & TYPEDEF MANAGEMENT
// ============================================================================

static void push_scope(TypeChecker *tc) {
    Scope *s = ARENA_NEW(tc->arena, Scope);
    s->parent = tc->current_scope;
    s->capacity = 16;
    s->symbols = ARENA_ARRAY(tc->arena, Symbol, 16);
    s->typedef_mark = tc->typedefs.len;
    s->tag_mark = tc->tags.len;
    tc->current_scope = s;
}

static void pop_scope(TypeChecker *tc) {
    if (tc->current_scope) {
        if (tc->current_scope->parent) {   // A block's typedefs and tags
            tc->typedefs.len = tc->current_scope->typedef_mark;
            tc->tags.len = tc->current_scope->tag_mark;
        }
        tc->current_scope = tc->current_scope->parent;
    }
}

static Symbol *lookup_in_current_scope(TypeChecker *tc, InternedStr name) {
    Scope *s = tc->current_scope;
    if (!s) return NULL;
    for (int i = 0; i < s->count; i++) {
        if (s->symbols[i].name == name) return &s->symbols[i];
    }
    return NULL;
}

static Symbol *lookup_symbol(TypeChecker *tc, InternedStr name) {
    for (Scope *s = tc->current_scope; s != NULL; s = s->parent) {
        for (int i = 0; i < s->count; i++) {
            if (s->symbols[i].name == name) return &s->symbols[i];
        }
    }
    return NULL;
}

static Symbol *insert_symbol(TypeChecker *tc, Symbol sym) {
    Scope *s = tc->current_scope;
    if (s->count >= s->capacity) {
        int new_cap = s->capacity * 2;
        Symbol *next = ARENA_ARRAY(tc->arena, Symbol, (size_t)new_cap);
        memcpy(next, s->symbols, sizeof(Symbol) * (size_t)s->count);
        s->symbols = next;
        s->capacity = new_cap;
    }
    s->symbols[s->count] = sym;
    return &s->symbols[s->count++];
}

// The outermost block scope, inside the file scope: what it holds was declared in a function
static Scope *function_scope(TypeChecker *tc) {
    Scope *s = tc->current_scope;
    if (!s || !s->parent) return NULL;
    while (s->parent->parent) s = s->parent;
    return s;
}

// Where the tag `name` in scope is in `tags`, the innermost one, or -1
static long find_struct_index(TypeChecker *tc, InternedStr name) {
    HirStructDef **tags = tc->tags.data;
    Scope *fs = tc->file_tags_only ? function_scope(tc) : NULL;
    size_t end = fs ? fs->tag_mark : tc->tags.len;
    for (size_t i = end; i-- > 0;) {
        if (tags[i]->name == name) return (long)i;
    }
    return -1;
}

static HirStructDef *find_struct(TypeChecker *tc, InternedStr name) {
    long i = find_struct_index(tc, name);
    return i < 0 ? NULL : ((HirStructDef **)tc->tags.data)[i];
}

// A type naming a struct that is not yet complete, as in `struct T *p;` before `struct T`
// is defined: it is given the struct's size once the definition is laid out, so that
// `sizeof *p` and `p + 1` work where the struct is complete
static void track_incomplete(TypeChecker *tc, HirType *t) {
    if (t->kind != HIR_TY_STRUCT || t->struct_def->is_complete) return;
    HirStructDef *d = t->struct_def;
    if (d->sized_later_count == d->sized_later_cap) {
        d->sized_later_cap = d->sized_later_cap ? d->sized_later_cap * 2 : 4;
        HirType **grown = arena_alloc_aligned(tc->arena, d->sized_later_cap * sizeof(HirType *), _Alignof(HirType *));
        if (d->sized_later_count) memcpy(grown, d->sized_later, d->sized_later_count * sizeof(HirType *));
        d->sized_later = grown;
    }
    d->sized_later[d->sized_later_count++] = t;
}

// A struct tag, incomplete until its definition is laid out. `struct T *p` may name a
// tag that is defined later or never, as in C.
static HirStructDef *declare_struct(TypeChecker *tc, InternedStr name, bool is_union, Span span) {
    HirStructDef *sdef = ARENA_NEW(tc->arena, HirStructDef);
    sdef->name = name;
    sdef->is_union = is_union;
    sdef->span = span;
    ARENA_VEC_PUSH(tc->arena, tc->structs, HirStructDef *) = sdef;
    ARENA_VEC_PUSH(tc->arena, tc->tags, HirStructDef *) = sdef;
    return sdef;
}

static HirType *resolve_ast_type(TypeChecker *tc, const AstType *ast_ty, Span span);
static long long array_length(TypeChecker *tc, const AstType *ast_ty, Span span);

// The field of `def` called `name`, or the anonymous member of `def` that has it inside
static HirField *find_member(const HirStructDef *def, InternedStr name) {
    for (int i = 0; i < def->field_count; i++) {
        HirField *f = &def->fields[i];
        if (f->name ? f->name == name : find_member(f->type->struct_def, name) != NULL) return f;
    }
    return NULL;
}

static HirType *const_type(TypeChecker *tc, HirType *t) {
    if (t->is_const || t->kind == HIR_TY_ERROR) return t;
    HirType *copy = ARENA_NEW(tc->arena, HirType);
    *copy = *t;
    track_incomplete(tc, copy);
    if (t->kind == HIR_TY_ARRAY) copy->array.elem = const_type(tc, t->array.elem);
    else                         copy->is_const = true;
    return copy;
}

// The type of `object.field`: a member of a `const` object is `const` as well
static HirType *member_type(TypeChecker *tc, const HirType *object, const HirField *field) {
    return object->is_const ? const_type(tc, field->type) : field->type;
}

static bool has_const_member(const HirType *t) {
    while (t->kind == HIR_TY_ARRAY) t = t->array.elem;
    if (t->kind != HIR_TY_STRUCT) return false;
    for (int i = 0; i < t->struct_def->field_count; i++) {
        const HirType *f = t->struct_def->fields[i].type;
        while (f->kind == HIR_TY_ARRAY) f = f->array.elem;
        if (f->is_const || has_const_member(f)) return true;
    }
    return false;
}

// Types whose values have no size: a struct that is not (yet) defined, or a function
static bool is_incomplete(const HirType *t) {
    return (t->kind == HIR_TY_STRUCT && !t->struct_def->is_complete) || t->kind == HIR_TY_FUNC;
}

static void report_incomplete(TypeChecker *tc, const HirType *t, Span span, const char *label) {
    char tbuf[160], msg[256];
    format_type_name(t, tbuf, sizeof(tbuf));
    if (t->kind == HIR_TY_FUNC) {
        snprintf(msg, sizeof(msg), "`%s` is a function type, which has no values", tbuf);
    } else {
        snprintf(msg, sizeof(msg), "`%s` is an incomplete type", tbuf);
    }
    diag_emit(tc->diag, DIAG_ERROR, span, msg, label);
}

// C adjusts a parameter declared as an array or a function to a pointer
static HirType *adjust_param_type(TypeChecker *tc, HirType *t) {
    if (t->kind == HIR_TY_ARRAY) return make_pointer_type(tc->arena, t->array.elem, false);
    if (t->kind == HIR_TY_FUNC) return make_pointer_type(tc->arena, t, false);
    return t;
}

// The alignment that `aligned` attribute `attr` asks for, or 0 after an error
static size_t attr_value(TypeChecker *tc, AstAttr *attr) {
    if (!attr->align) return 16;   // The largest alignment of any x86-64 type
    if (!attr->cached_align) {
        long long n = 0;
        attr->cached_align = -1;
        if (eval_int_constant(tc, attr->align, "alignment", &n)) {
            if (n == 0 && attr->is_alignas) {
                attr->cached_align = -2;   // `_Alignas(0)` changes nothing
            } else if (n <= 0 || (n & (n - 1)) != 0) {
                diag_emit(tc->diag, DIAG_ERROR, attr->align->span, "an alignment must be a positive power of 2",
                          "invalid alignment");
            } else if (n > MAX_ALIGNMENT) {
                diag_emit(tc->diag, DIAG_ERROR, attr->align->span, "alignment is too large",
                          "the limit is 268435456 bytes");
            } else {
                attr->cached_align = n;
            }
        }
    }
    return attr->cached_align > 0 ? (size_t)attr->cached_align : 0;
}

// The largest alignment in `attrs`, for a variable or member; 0 if there is none
static size_t largest_alignment(TypeChecker *tc, AstAttr *attrs) {
    size_t largest = 0;
    for (; attrs; attrs = attrs->next) {
        size_t n = attrs->is_packed ? 0 : attr_value(tc, attrs);
        if (n > largest) largest = n;
    }
    return largest;
}

// The last alignment in `attrs`, which is the one that counts for a type; 0 if none
static size_t last_alignment(TypeChecker *tc, AstAttr *attrs) {
    while (attrs && attrs->is_packed) attrs = attrs->next;
    return attrs ? attr_value(tc, attrs) : 0;
}

static bool is_packed(const AstAttr *attrs) {
    while (attrs && !attrs->is_packed) attrs = attrs->next;
    return attrs != NULL;
}

// `t` with alignment `align`. Values keep the same type; only where they are placed changes.
static HirType *with_alignment(TypeChecker *tc, HirType *t, size_t align) {
    if (align == 0 || align == t->align || t->kind == HIR_TY_ERROR) return t;
    HirType *copy = ARENA_NEW(tc->arena, HirType);
    *copy = *t;
    track_incomplete(tc, copy);
    copy->align = align;
    return copy;
}

// The type of a variable declared with `attrs`, which can only raise its alignment
static HirType *variable_type(TypeChecker *tc, HirType *t, AstAttr *attrs) {
    size_t align = largest_alignment(tc, attrs);
    return align > t->align ? with_alignment(tc, t, align) : t;
}

// The type that `typedef ast ... attrs` names. Unlike elsewhere, `aligned` can lower the
// alignment, except that of a struct not defined before the typedef, as in gcc.
static HirType *resolve_typedef(TypeChecker *tc, const AstType *ast, AstAttr *attrs,
                                bool was_incomplete, Span span) {
    HirType *t = resolve_ast_type(tc, ast, span);
    size_t align = last_alignment(tc, attrs);
    if (was_incomplete && align < t->align) return t;
    return with_alignment(tc, t, align);
}

// Typedefs are declared before struct layouts are computed, so a type resolved at the
// `typedef` would keep a struct's size as 0. Resolving again on each use sees the
// final layout. A typedef can only name earlier typedefs, so this cannot loop.
static HirType *find_typedef(TypeChecker *tc, InternedStr alias) {
    const TypedefEntry *typedefs = tc->typedefs.data;
    for (size_t i = tc->typedefs.len; i-- > 0;) {   // The innermost one
        if (typedefs[i].alias != alias) continue;
        if (typedefs[i].ast && typedefs[i].target->kind != HIR_TY_ERROR) {
            // Tags in it mean those of the typedef's scope, not those of a block here
            Scope *fs = function_scope(tc);
            bool saved = tc->file_tags_only;
            tc->file_tags_only = saved || !fs || i < fs->typedef_mark;
            HirType *t = resolve_typedef(tc, typedefs[i].ast, typedefs[i].attrs, typedefs[i].was_incomplete,
                                         typedefs[i].span);
            tc->file_tags_only = saved;
            return t;
        }
        return typedefs[i].target;
    }
    return NULL;
}

// ============================================================================
// 3. AST TYPE -> CANONICAL HIR TYPE RESOLUTION
// ============================================================================

// Array elements are `sizeof(T)` apart, so each is aligned only if that is a multiple of
// the alignment of `T`; an `aligned` typedef can break this
static bool check_element_alignment(TypeChecker *tc, const HirType *elem, Span span) {
    if (elem->size % elem->align == 0) return true;
    char tbuf[128], msg[256];
    format_type_name(elem, tbuf, sizeof(tbuf));
    snprintf(msg, sizeof(msg), "array elements of type `%s` would be misaligned: its size is %zu and its alignment %zu",
             tbuf, elem->size, elem->align);
    diag_emit(tc->diag, DIAG_ERROR, span, msg, "the size must be a multiple of the alignment");
    return false;
}

// The element type of array type `ast_ty`
static HirType *resolve_array_element(TypeChecker *tc, const AstType *ast_ty, Span span) {
    HirType *elem = resolve_ast_type(tc, ast_ty->array.elem, span);
    if (elem->kind == HIR_TY_ERROR) return elem;
    if (elem->kind == HIR_TY_VOID || is_incomplete(elem)) {
        report_incomplete(tc, elem, span, "array elements need a complete type");
        return tc->ty_error;
    }
    return check_element_alignment(tc, elem, span) ? elem : tc->ty_error;
}

// The type of `T name[] = ...`: its length is 0 until check_init_list sets it
static HirType *resolve_unsized_array(TypeChecker *tc, const AstType *ast_ty, Span span) {
    HirType *elem = resolve_array_element(tc, ast_ty, span);
    return elem->kind == HIR_TY_ERROR ? elem : make_array_type(tc->arena, elem, 0);
}

static HirType *resolve_typeof(TypeChecker *tc, const AstType *ast_ty, Span span);

static HirType *resolve_ast_type_inner(TypeChecker *tc, const AstType *ast_ty, Span span);

// `_Atomic` applies to the type, as `const` does. Its values must fit an atomic instruction.
static HirType *resolve_ast_type(TypeChecker *tc, const AstType *ast_ty, Span span) {
    HirType *t = resolve_ast_type_inner(tc, ast_ty, span);
    if (!ast_ty->is_atomic || t->is_atomic || t->kind == HIR_TY_ERROR) return t;
    bool is_scalar = is_integer_type(t) || t->kind == HIR_TY_POINTER || t->kind == HIR_TY_FLOAT ||
                     t->kind == HIR_TY_DOUBLE;
    if (!is_scalar || !(t->size == 1 || t->size == 2 || t->size == 4 || t->size == 8)) {
        diag_emit(tc->diag, DIAG_ERROR, span, "`_Atomic` is only supported on integers, pointers, `float` and `double`",
                  "unsupported `_Atomic` type");
        return t;
    }
    HirType *copy = ARENA_NEW(tc->arena, HirType);
    *copy = *t;
    track_incomplete(tc, copy);
    copy->is_atomic = true;
    return copy;
}

static HirType *resolve_ast_type_inner(TypeChecker *tc, const AstType *ast_ty, Span span) {
    if (!ast_ty) return tc->ty_error;

    HirType *base = tc->ty_error;
    switch (ast_ty->kind) {
        case TYPE_VOID:   base = tc->ty_void; break;
        case TYPE_BOOL:   base = tc->ty_bool; break;
        case TYPE_CHAR:   base = ast_ty->is_twin ? tc->ty_schar : int_type_of(tc, HIR_TY_CHAR, ast_ty->is_unsigned); break;
        case TYPE_SHORT:  base = int_type_of(tc, HIR_TY_SHORT, ast_ty->is_unsigned); break;
        case TYPE_INT:    base = int_type_of(tc, HIR_TY_INT, ast_ty->is_unsigned); break;
        case TYPE_LONG:
            base = !ast_ty->is_twin ? int_type_of(tc, HIR_TY_LONG, ast_ty->is_unsigned)
                 : ast_ty->is_unsigned ? tc->ty_ullong : tc->ty_llong;
            break;
        case TYPE_FLOAT:  base = tc->ty_float; break;
        case TYPE_DOUBLE: base = tc->ty_double; break;
        case TYPE_LONG_DOUBLE: base = tc->ty_long_double; break;
        case TYPE_FLOAT128: base = tc->ty_float128; break;
        case TYPE_INT128: base = tc->ty_int128[ast_ty->is_unsigned]; break;

        case TYPE_POINTER: {
            HirType *inner = resolve_ast_type(tc, ast_ty->pointee, span);
            return make_pointer_type(tc->arena, inner, ast_ty->is_const);
        }

        case TYPE_ARRAY: {
            HirType *elem = resolve_array_element(tc, ast_ty, span);
            if (elem->kind == HIR_TY_ERROR) return elem;
            long long length = array_length(tc, ast_ty, span);
            if (length <= 0) return tc->ty_error;
            return make_array_type(tc->arena, elem, (int)length);
        }

        case TYPE_FUNCTION: {
            HirType *fn = ARENA_NEW(tc->arena, HirType);
            fn->kind = HIR_TY_FUNC;
            fn->align = 1;
            fn->func.ret = resolve_ast_type(tc, ast_ty->func.ret, span);
            if (fn->func.ret->kind == HIR_TY_ARRAY || fn->func.ret->kind == HIR_TY_FUNC) {
                diag_emit(tc->diag, DIAG_ERROR, span,
                          fn->func.ret->kind == HIR_TY_ARRAY ? "a function cannot return an array"
                                                             : "a function cannot return a function",
                          "return a pointer instead");
                fn->func.ret = tc->ty_error;
            }
            fn->func.param_count = ast_ty->func.param_count;
            fn->func.is_variadic = ast_ty->func.is_variadic;
            fn->func.params = ARENA_ARRAY(tc->arena, HirType *, (size_t)(fn->func.param_count + 1));
            for (int i = 0; i < fn->func.param_count; i++) {
                const AstField *param = &ast_ty->func.params[i];
                HirType *pty;
                if (param->type->kind == TYPE_ARRAY) {
                    // `T a[]` and `T a[N]` declare a `T *` parameter: no size is needed
                    HirType *elem = resolve_ast_type(tc, param->type->array.elem, param->span);
                    pty = elem->kind == HIR_TY_ERROR ? elem : make_pointer_type(tc->arena, elem, false);
                } else {
                    pty = adjust_param_type(tc, resolve_ast_type(tc, param->type, param->span));
                }
                if (pty->kind == HIR_TY_VOID) {
                    diag_emit(tc->diag, DIAG_ERROR, param->span, "a parameter cannot have type `void`",
                              "invalid parameter type");
                    pty = tc->ty_error;
                }
                fn->func.params[i] = pty;
            }
            return fn;
        }

        case TYPE_ENUM:
            base = ast_ty->enum_def->resolved;
            if (!base) {
                char msg[128];
                snprintf(msg, sizeof(msg), "`enum %s` is used without a definition before it",
                         ast_ty->enum_def->tag ? ast_ty->enum_def->tag : "(anonymous)");
                diag_emit(tc->diag, DIAG_ERROR, span, msg, "its values are not known here");
                return tc->ty_error;
            }
            break;

        case TYPE_MODE: {
            HirType *of = resolve_ast_type(tc, ast_ty->mode.base, span);
            if (of->kind == HIR_TY_ERROR) return of;
            const AstModeAttr *m = &ast_ty->mode.attr;
            bool is_const = of->is_const;
            char tbuf[128], msg[256];
            if (m->size) {
                size_t size = (size_t)m->size;
                if (!(m->is_float ? is_float_type(of) : is_integer_type(of) && of->kind != HIR_TY_BOOL)) {
                    format_type_name(of, tbuf, sizeof(tbuf));
                    snprintf(msg, sizeof(msg), "this `mode` needs %s type, not `%s`",
                             m->is_float ? "a floating" : "an integer", tbuf);
                    diag_emit(tc->diag, DIAG_ERROR, span, msg, "wrong type for the mode");
                    return tc->ty_error;
                }
                of = m->is_float ? (size == 4 ? tc->ty_float : size == 8 ? tc->ty_double : tc->ty_float128)
                   : size == 16 ? tc->ty_int128[of->is_unsigned]
                   : int_type_of(tc, size == 1 ? HIR_TY_CHAR : size == 2 ? HIR_TY_SHORT : size == 4 ? HIR_TY_INT : HIR_TY_LONG,
                                 of->is_unsigned);
                if (m->count) of = vector_of(tc, of, m->count);
            }
            if (m->vector_size) {
                long long n = 0;
                if (!eval_int_constant(tc, m->vector_size, "vector size", &n)) return tc->ty_error;
                if (!(is_integer_type(of) && of->kind != HIR_TY_BOOL) && !is_float_type(of)) {
                    format_type_name(of, tbuf, sizeof(tbuf));
                    snprintf(msg, sizeof(msg), "`vector_size` needs an integer or floating type, not `%s`", tbuf);
                    diag_emit(tc->diag, DIAG_ERROR, span, msg, "wrong type for a vector");
                    return tc->ty_error;
                }
                long long count = n > 0 && n % (long long)of->size == 0 ? n / (long long)of->size : 0;
                if (count <= 0 || (count & (count - 1)) || n > 1024) {
                    diag_emit(tc->diag, DIAG_ERROR, m->vector_size->span,
                              "a vector's size must be its element's size times a power of 2, up to 1024 bytes",
                              "invalid vector size");
                    return tc->ty_error;
                }
                of = vector_of(tc, of, (int)count);
            }
            return is_const ? const_type(tc, of) : of;
        }

        case TYPE_TYPEOF:
            base = resolve_typeof(tc, ast_ty, span);
            if (base->kind == HIR_TY_ERROR) return base;
            break;

        case TYPE_TYPEDEF_NAME: {
            HirType *aliased = find_typedef(tc, ast_ty->typedef_name);
            if (!aliased) {
                char msg[128];
                snprintf(msg, sizeof(msg), "use of undeclared type name `%s`", ast_ty->typedef_name);
                diag_emit(tc->diag, DIAG_ERROR, span, msg, "unknown type alias");
                return tc->ty_error;
            }
            base = aliased;
            break;
        }

        case TYPE_STRUCT: {
            HirStructDef *sdef = find_struct(tc, ast_ty->struct_name);
            if (!sdef) {
                sdef = declare_struct(tc, ast_ty->struct_name, ast_ty->is_union, span);
            } else if (sdef->is_union != ast_ty->is_union) {
                char msg[160];
                snprintf(msg, sizeof(msg), "`%s` is declared as a %s, not a %s", ast_ty->struct_name,
                         sdef->is_union ? "union" : "struct", ast_ty->is_union ? "union" : "struct");
                diag_emit(tc->diag, DIAG_ERROR, span, msg, "wrong tag kind");
                return tc->ty_error;
            }
            HirType *st = ARENA_NEW(tc->arena, HirType);
            st->kind = HIR_TY_STRUCT;
            st->is_const = ast_ty->is_const;
            st->struct_def = sdef;
            st->size = sdef->size;
            st->align = sdef->align;
            track_incomplete(tc, st);
            return st;
        }
    }

    if (ast_ty->is_complex && (is_float_type(base) || base->kind == HIR_TY_LONG_DOUBLE)) base = complex_of(tc, base);
    if (ast_ty->is_const && !base->is_const) {
        HirType *copy = ARENA_NEW(tc->arena, HirType);
        *copy = *base;
        track_incomplete(tc, copy);
        copy->is_const = true;
        return copy;
    }
    return base;
}

// C's null pointer constants: `0`, and `(void *)0`, which is `NULL`
static bool is_null_constant(const AstExpr *e) {
    while (e && e->kind == EXPR_GENERIC) e = e->generic.picked;
    if (!e) return false;
    if (e->kind == EXPR_CAST && e->cast.type->kind == TYPE_POINTER &&
        e->cast.type->pointee->kind == TYPE_VOID && !e->cast.type->pointee->is_const) {
        e = e->cast.operand;
    }
    return e->kind == EXPR_INT_LIT && e->int_val == 0;
}

// Allows assigning `0` (null), `void*`, or decaying `T[N]` arrays to `T*`
static bool is_assignable(const HirType *target, const AstExpr *rhs_ast, const HirType *rhs_ty) {
    if (target->kind == HIR_TY_ERROR || rhs_ty->kind == HIR_TY_ERROR) return true;
    if (types_equal(target, rhs_ty)) return true;

    // Numeric widening/coercion (int <-> float/double/char, and complex numbers)
    if (is_arith_type(target) && is_arith_type(rhs_ty)) return true;

    // `_Bool ok = p;`: whether `p` is not null
    if (target->kind == HIR_TY_BOOL && is_address_type(rhs_ty)) return true;

    if (target->kind == HIR_TY_POINTER) {
        if (is_null_constant(rhs_ast)) return true;

        // `const void *address = sin;`, as gcc and clang allow (POSIX's `dlsym` needs it), and
        // comparing the two. The way back takes a cast: `void (*lend)(const int *) = data`
        // could make a function that frees its argument look like one that only borrows it.
        if (is_func_ptr(rhs_ty) && target->pointee->kind == HIR_TY_VOID) return true;
        // Otherwise C has no implicit conversion for function pointers
        if (is_func_ptr(target) || is_func_ptr(rhs_ty)) return false;

        // `void *` <-> `T *`
        if (rhs_ty->kind == HIR_TY_POINTER &&
            (rhs_ty->pointee->kind == HIR_TY_VOID || target->pointee->kind == HIR_TY_VOID)) {
            return true;
        }

        // Fixed-size array `T[N]` decays to `T *`
        if (rhs_ty->kind == HIR_TY_ARRAY &&
            (types_equal(target->pointee, rhs_ty->array.elem) || target->pointee->kind == HIR_TY_VOID)) {
            return true;
        }
    }
    return false;
}

// ============================================================================
// 4. EXPRESSION TYPE CHECKING & LOWERING
// ============================================================================

static HirExpr *check_expr(TypeChecker *tc, const AstExpr *expr);

// Checks `va_start(ap, last)`, `va_end(ap)` and `va_copy(dst, src)`
// `__builtin_constant_p(e)` is 1 if `e` is an integer constant, and `__builtin_ia32_pause()` is
// the `pause` instruction. `__builtin_unreachable()` and
// `__builtin_trap()` call `abort()`, so that a path that
// reaches one ends, also for the safety checks. `__builtin_expect(e, c)` is `e`, as a
// `long`. NULL for another name.
static HirExpr *plain_value(TypeChecker *tc, HirExpr *e, HirType **type);
static Label *find_label(TypeChecker *tc, InternedStr name, Span span);

// The types that can be declared, but of which no value can be computed yet
static bool is_declaration_only(const HirType *t) {
    return t->kind == HIR_TY_FLOAT128 || t->kind == HIR_TY_VECTOR;
}
static HirExpr *transparent_arg(TypeChecker *tc, const HirType *param, const AstExpr *ast, HirExpr *arg);

static HirExpr *new_node(TypeChecker *tc, HirExprKind kind, HirType *type, Span span) {
    HirExpr *e = ARENA_NEW(tc->arena, HirExpr);
    e->kind = kind;
    e->type = type;
    e->span = span;
    return e;
}

static HirExpr *int_node(TypeChecker *tc, HirType *type, unsigned long long v, Span span) {
    HirExpr *e = new_node(tc, HIR_EXPR_INT_LIT, type, span);
    e->int_val = hir_int_normalize(type, v);
    return e;
}

static HirExpr *binary_node(TypeChecker *tc, TokenType op, HirExpr *lhs, HirExpr *rhs, HirType *type) {
    HirExpr *e = new_node(tc, HIR_EXPR_BINARY, type, lhs->span);
    e->binary.op = op;
    e->binary.lhs = lhs;
    e->binary.rhs = rhs;
    return e;
}

// A call of `symbol` in libgcc or libm, which needs no declaration: its arguments already
// have the types of its parameters
static HirExpr *runtime_call(TypeChecker *tc, const char *symbol, HirType *ret, HirExpr *arg, Span span) {
    HirExpr *call = new_node(tc, HIR_EXPR_CALL, ret, span);
    call->call.func_name = call->call.link_name = intern_cstr(tc->interner, symbol);
    call->call.args = ARENA_ARRAY(tc->arena, HirExpr *, 1);
    call->call.args[0] = arg;
    call->call.arg_count = call->call.fixed_arg_count = 1;
    return call;
}

// A local without a name, set to `value`, whose declaration is added to `stmts`: so that
// `value` is computed once, and used more than once
static HirExpr *temporary(TypeChecker *tc, HirExpr *value, ArenaVec *stmts) {
    HirStmt *decl = ARENA_NEW(tc->arena, HirStmt);
    decl->kind = HIR_STMT_LOCAL_DECL;
    decl->span = value->span;
    decl->local_decl.name = intern_cstr(tc->interner, "(temporary)");
    decl->local_decl.local_id = tc->next_local_id++;
    decl->local_decl.type = value->type;
    decl->local_decl.init = value;
    ARENA_VEC_PUSH(tc->arena, *stmts, HirStmt *) = decl;
    HirExpr *var = new_node(tc, HIR_EXPR_VAR, value->type, value->span);
    var->is_lvalue = true;
    var->var.name = decl->local_decl.name;
    var->var.local_id = decl->local_decl.local_id;
    return var;
}

// False, with an error, unless the built-in has from `lo` to `hi` arguments
static bool builtin_arg_count(TypeChecker *tc, const AstExpr *expr, int lo, int hi) {
    int n = expr->call.arg_count;
    if (n >= lo && n <= hi) return true;
    char msg[128];
    if (lo == hi) {
        snprintf(msg, sizeof(msg), "`%s` takes %d argument%s", expr->call.callee->ident, lo, lo == 1 ? "" : "s");
    } else {
        snprintf(msg, sizeof(msg), "`%s` takes %d to %d arguments", expr->call.callee->ident, lo, hi);
    }
    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "wrong number of arguments");
    return false;
}

// Argument `i` of a built-in, checked: NULL, with an error, unless it is a real number
// (an integer if `integer`)
static HirExpr *number_arg(TypeChecker *tc, const AstExpr *expr, int i, bool integer) {
    HirExpr *x = check_expr(tc, expr->call.args[i]);
    if (x->type->kind == HIR_TY_ERROR) return NULL;
    x = promote_bits(tc, x);
    if (integer ? is_integer_type(x->type) : is_arith_type(x->type) && !is_complex_type(x->type)) return x;
    char msg[160], tbuf[96];
    format_type_name(x->type, tbuf, sizeof(tbuf));
    snprintf(msg, sizeof(msg), "`%s` needs %s, not `%s`", expr->call.callee->ident,
             integer ? "an integer" : "a real number", tbuf);
    diag_emit(tc->diag, DIAG_ERROR, x->span, msg, "wrong type");
    return NULL;
}

// The number of 1 bits, and of 0 bits below the lowest 1, in `u`
static int count_ones(unsigned long long u) {
    int n = 0;
    for (; u; u &= u - 1) n++;
    return n;
}

static int trailing_zeros(unsigned long long u) {
    int n = 0;
    for (; u && !(u & 1); u >>= 1) n++;
    return n;
}

// The number of bits up to the highest 1 in `u`
static int bit_width(unsigned long long u) {
    int n = 0;
    for (; u; u >>= 1) n++;
    return n;
}

static unsigned long long swap_bytes(unsigned long long u, int bytes) {
    unsigned long long r = 0;
    for (int i = 0; i < bytes; i++) r |= ((u >> (8 * i)) & 0xff) << (8 * (bytes - 1 - i));
    return r;
}

// gcc's built-ins for floating-point constants and tests, and for counting bits, which
// <math.h> and <stdbit.h> use when the compiler is gcc. NULL if `name` is none of them.
static HirExpr *check_number_builtin(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    const char *name = expr->call.callee->ident;
    if (strncmp(name, "__builtin_", 10) != 0) return NULL;
    const char *base = name + 10;
    Span span = expr->span;
    ConstVal v;
    const char *why;

    // `HUGE_VAL`, `INFINITY`, `NAN` and `SNAN`: `__builtin_nan("")`, with a `NaN`'s payload
    static const char *const consts[] = { "huge_val", "inf", "nan", "nans" };
    for (int k = 0; k < 4; k++) {
        size_t n = strlen(consts[k]);
        const char *suffix = base + n;
        if (strncmp(base, consts[k], n) != 0 || (*suffix && strcmp(suffix, "f") != 0 && strcmp(suffix, "l") != 0)) {
            continue;
        }
        bool is_nan = k >= 2, is_float = *suffix == 'f', is_long = *suffix == 'l';
        if (!builtin_arg_count(tc, expr, is_nan, is_nan)) return out;
        uint64_t bits = 0x7ff0000000000000ull;   // Infinity
        if (is_nan) {
            const AstExpr *arg = expr->call.args[0];
            unsigned long long payload = 0;
            char *end = "";
            if (arg->kind == EXPR_STRING_LIT && arg->str_val[0]) payload = strtoull(arg->str_val, &end, 0);
            if (arg->kind != EXPR_STRING_LIT || *end) {
                diag_emit(tc->diag, DIAG_ERROR, arg->span, "a `NaN`'s payload must be a string with a number",
                          "such as `\"\"` or `\"0x12\"`");
                return out;
            }
            // The quiet bit set for `nan` and clear for `nans`, which then needs another bit.
            // A `float` has the top 22 bits of a `double`'s payload: converting a signaling one
            // to `float` makes it quiet.
            uint64_t quiet = is_long ? 1ull << 62 : 1ull << 51;
            payload = is_float ? (payload & 0x3fffff) << 29 : payload & (quiet - 1);
            bits = is_long ? payload | (k == 2 ? quiet : payload ? 0 : quiet >> 1)
                           : bits | payload | (k == 2 ? quiet : payload ? 0 : quiet >> 1);
        }
        out->kind = HIR_EXPR_FLOAT_LIT;
        if (is_long) {
            // x87: the explicit integer bit of the significand, then the quiet bit; an
            // exponent of all ones
            out->type = tc->ty_long_double;
            uint64_t significand = (1ull << 63) | (is_nan ? bits : 0);
            uint16_t exponent = 0x7fff;
            memset(&out->ld_val, 0, sizeof(out->ld_val));
            memcpy(out->ld_val.bytes, &significand, 8);
            memcpy(out->ld_val.bytes + 8, &exponent, 2);
            return out;
        }
        out->type = is_float ? tc->ty_float : tc->ty_double;
        memcpy(&out->float_val, &bits, sizeof(bits));
        return out;
    }

    // `signbit(x)`, as gcc computes it: 1 for a constant or a `double`, and the sign bit
    // itself for a `float`. `copysign` gives the sign of a zero or a `NaN` too.
    if (strcmp(base, "signbit") == 0 || strcmp(base, "signbitf") == 0 || strcmp(base, "signbitl") == 0) {
        if (!builtin_arg_count(tc, expr, 1, 1)) return out;
        HirExpr *x = number_arg(tc, expr, 0, false);
        if (!x) return out;
        bool is_float = base[7] == 'f', is_long = base[7] == 'l';
        HirType *ty = is_float ? tc->ty_float : is_long ? tc->ty_long_double : tc->ty_double;
        x = coerce_numeric(tc, x, ty);
        if (eval_const(x, &v, &why) && v.is_float) {
            if (is_long) return int_node(tc, tc->ty_int, ld_make(v.ld).bytes[9] >> 7, span);
            uint64_t bits;
            memcpy(&bits, &v.f, sizeof(bits));
            return int_node(tc, tc->ty_int, bits >> 63, span);
        }
        HirExpr *one = new_node(tc, HIR_EXPR_FLOAT_LIT, ty, span);
        if (is_long) one->ld_val = ld_make(1.0L);
        else one->float_val = 1.0;
        HirExpr *call = new_node(tc, HIR_EXPR_CALL, ty, span);
        call->call.func_name = call->call.link_name =
            intern_cstr(tc->interner, is_float ? "copysignf" : is_long ? "copysignl" : "copysign");
        call->call.args = ARENA_ARRAY(tc->arena, HirExpr *, 2);
        call->call.args[0] = one;
        call->call.args[1] = x;
        call->call.arg_count = call->call.fixed_arg_count = 2;
        HirExpr *zero = new_node(tc, HIR_EXPR_FLOAT_LIT, ty, span);
        HirExpr *neg = binary_node(tc, TOKEN_LT, call, zero, tc->ty_int);
        if (!is_float && !is_long) return neg;
        // The sign bit of a `float`, and the x87's C1 flag for a `long double`
        out->kind = HIR_EXPR_CONDITIONAL;
        out->type = tc->ty_int;
        out->conditional.cond = neg;
        out->conditional.then_expr = int_node(tc, tc->ty_int, is_long ? 0x200 : 0x80000000u, span);
        out->conditional.else_expr = int_node(tc, tc->ty_int, 0, span);
        return out;
    }

    // `isgreater(x, y)` and the others in <math.h>: comparisons that are false for a `NaN`
    static const struct { const char *name; TokenType op; } compares[] = {
        { "isgreater", TOKEN_GT }, { "isgreaterequal", TOKEN_GT_EQUAL }, { "isless", TOKEN_LT },
        { "islessequal", TOKEN_LT_EQUAL }, { "islessgreater", TOKEN_BANG_EQUAL }, { "isunordered", TOKEN_EQUAL_EQUAL },
    };
    for (size_t k = 0; k < sizeof(compares) / sizeof(compares[0]); k++) {
        if (strcmp(base, compares[k].name) != 0) continue;
        if (!builtin_arg_count(tc, expr, 2, 2)) return out;
        HirExpr *x = number_arg(tc, expr, 0, false);
        if (!x) return out;
        HirExpr *y = number_arg(tc, expr, 1, false);
        if (!y) return out;
        if (!is_float_type(x->type) && !is_float_type(y->type)) {
            char msg[128];
            snprintf(msg, sizeof(msg), "`%s` needs a floating-point argument", name);
            diag_emit(tc->diag, DIAG_ERROR, span, msg, "both are integers");
            return out;
        }
        HirType *common = arith_common_type(tc, x->type, y->type);
        x = coerce_numeric(tc, x, common);
        y = coerce_numeric(tc, y, common);
        TokenType op = compares[k].op;
        if (op != TOKEN_BANG_EQUAL && op != TOKEN_EQUAL_EQUAL) return binary_node(tc, op, x, y, tc->ty_int);
        // `x < y || x > y`, and `x != x || y != y`, each operand computed once (in a function;
        // outside one, they are constants)
        ArenaVec stmts = {0};
        if (tc->current_func) {
            x = temporary(tc, x, &stmts);
            y = temporary(tc, y, &stmts);
        }
        HirExpr *test = op == TOKEN_BANG_EQUAL
            ? binary_node(tc, TOKEN_PIPE_PIPE, binary_node(tc, TOKEN_LT, x, y, tc->ty_int),
                          binary_node(tc, TOKEN_GT, x, y, tc->ty_int), tc->ty_int)
            : binary_node(tc, TOKEN_PIPE_PIPE, binary_node(tc, TOKEN_BANG_EQUAL, x, x, tc->ty_int),
                          binary_node(tc, TOKEN_BANG_EQUAL, y, y, tc->ty_int), tc->ty_int);
        if (!stmts.len) return test;
        HirStmt *body = ARENA_NEW(tc->arena, HirStmt);
        body->kind = HIR_STMT_BLOCK;
        body->span = span;
        body->block.stmts = stmts.data;
        body->block.stmt_count = (int)stmts.len;
        out->kind = HIR_EXPR_STMT;
        out->type = tc->ty_int;
        out->block.body = body;
        out->block.value = test;
        return out;
    }

    // Bits: `__builtin_clz(x)` and the others, which libgcc computes, as gcc has it do when
    // the processor may not have `lzcnt` or `popcnt`. Constants are folded.
    static const char *const bit_ops[] = { "clz", "ctz", "popcount", "ffs", "parity" };
    for (int k = 0; k < 5; k++) {
        size_t n = strlen(bit_ops[k]);
        const char *suffix = base + n;
        if (strncmp(base, bit_ops[k], n) != 0 || (*suffix && strcmp(suffix, "l") != 0 && strcmp(suffix, "ll") != 0)) {
            continue;
        }
        if (!builtin_arg_count(tc, expr, 1, 1)) return out;
        HirExpr *x = number_arg(tc, expr, 0, true);
        if (!x) return out;
        bool wide = *suffix != '\0';
        x = coerce_numeric(tc, x, !wide ? tc->ty_uint : suffix[1] ? tc->ty_ullong : tc->ty_ulong);
        if (eval_const(x, &v, &why) && !v.is_float && (v.i != 0 || k >= 2)) {
            unsigned long long u = wide ? (unsigned long long)v.i : (unsigned)v.i;
            int r = 0;
            switch (k) {
                case 0: r = (wide ? 64 : 32) - bit_width(u); break;
                case 1: r = trailing_zeros(u); break;
                case 2: r = count_ones(u); break;
                case 3: r = u ? trailing_zeros(u) + 1 : 0; break;
                default: r = count_ones(u) & 1; break;
            }
            return int_node(tc, tc->ty_int, (unsigned long long)r, span);
        }
        char symbol[24];
        snprintf(symbol, sizeof(symbol), "__%sdi2", bit_ops[k]);
        HirExpr *call = runtime_call(tc, symbol, tc->ty_int, coerce_numeric(tc, x, tc->ty_ulong), span);
        // A 32-bit value has 32 more zeros above it in 64 bits
        if (k == 0 && !wide) return binary_node(tc, TOKEN_MINUS, call, int_node(tc, tc->ty_int, 32, span), tc->ty_int);
        return call;
    }

    // `__builtin_bswap32(x)`: its bytes in the other order
    int swap_bits = strcmp(base, "bswap16") == 0 ? 16 : strcmp(base, "bswap32") == 0 ? 32
                  : strcmp(base, "bswap64") == 0 ? 64 : 0;
    if (swap_bits) {
        if (!builtin_arg_count(tc, expr, 1, 1)) return out;
        HirExpr *x = number_arg(tc, expr, 0, true);
        if (!x) return out;
        HirType *ty = swap_bits == 16 ? tc->ty_ushort : swap_bits == 32 ? tc->ty_uint : tc->ty_ulong;
        x = coerce_numeric(tc, x, ty);
        if (eval_const(x, &v, &why) && !v.is_float) {
            return int_node(tc, ty, swap_bytes((unsigned long long)v.i, swap_bits / 8), span);
        }
        if (swap_bits == 64) return runtime_call(tc, "__bswapdi2", ty, x, span);
        HirExpr *call = runtime_call(tc, "__bswapsi2", tc->ty_uint, coerce_numeric(tc, x, tc->ty_uint), span);
        if (swap_bits == 32) return call;
        // Two bytes end up at the top of four
        return coerce_numeric(tc, binary_node(tc, TOKEN_RSHIFT, call, int_node(tc, tc->ty_int, 16, span), tc->ty_uint),
                              ty);
    }

    // `__builtin_prefetch(p, rw, locality)`: only a hint, but `p` is computed
    if (strcmp(base, "prefetch") == 0) {
        if (!builtin_arg_count(tc, expr, 1, 3)) return out;
        HirExpr *p = check_expr(tc, expr->call.args[0]);
        if (p->type->kind == HIR_TY_ERROR) return out;
        HirType *pty;
        p = plain_value(tc, p, &pty);
        if (p->type->kind != HIR_TY_POINTER) {
            diag_emit(tc->diag, DIAG_ERROR, p->span, "`__builtin_prefetch` needs a pointer", "not a pointer");
            return out;
        }
        for (int i = 1; i < expr->call.arg_count; i++) {
            HirExpr *c = check_expr(tc, expr->call.args[i]);
            if (c->type->kind == HIR_TY_ERROR) return out;
            if (!is_integer_type(c->type) || !eval_const(c, &v, &why)) {
                diag_emit(tc->diag, DIAG_ERROR, c->span, "`__builtin_prefetch` needs constant hints",
                          "not an integer constant");
                return out;
            }
        }
        out->kind = HIR_EXPR_CAST;
        out->type = tc->ty_void;
        out->unary.operand = p;
        return out;
    }
    return NULL;
}

static HirExpr *check_gnu_builtin(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    InternedStr name = expr->call.callee->ident;
    HirExpr *number = check_number_builtin(tc, expr, out);
    if (number) return number;
    if (strcmp(name, "__builtin_constant_p") == 0) {
        // 1 for an integer constant expression; the operand is not evaluated
        if (expr->call.arg_count != 1) {
            diag_emit(tc->diag, DIAG_ERROR, expr->span, "`__builtin_constant_p` takes 1 argument",
                      "wrong number of arguments");
            return out;
        }
        HirExpr *value = check_expr(tc, expr->call.args[0]);
        if (value->type->kind == HIR_TY_ERROR) return out;
        ConstVal v;
        const char *why;
        out->kind = HIR_EXPR_INT_LIT;
        out->type = tc->ty_int;
        out->int_val = is_integer_type(value->type) && eval_const(value, &v, &why);
        return out;
    }
    if (strcmp(name, "__builtin_ia32_pause") == 0) {   // The `pause` instruction, for spin loops
        if (expr->call.arg_count != 0) {
            diag_emit(tc->diag, DIAG_ERROR, expr->span, "`__builtin_ia32_pause` takes 0 arguments",
                      "wrong number of arguments");
            return out;
        }
        HirAsm *a = ARENA_NEW(tc->arena, HirAsm);
        a->tmpl = "pause";
        a->tmpl_len = 5;
        a->is_basic = true;
        InternedStr asm_name = intern_cstr(tc->interner, "__asm__");
        out->kind = HIR_EXPR_CALL;
        out->type = tc->ty_void;
        out->call.func_name = asm_name;
        out->call.link_name = asm_name;
        out->call.asm_info = a;
        return out;
    }
    if (strcmp(name, "__builtin_complex") == 0) {   // `CMPLX(x, y)` in <complex.h>
        if (expr->call.arg_count != 2) {
            diag_emit(tc->diag, DIAG_ERROR, expr->span, "`__builtin_complex` takes 2 arguments",
                      "wrong number of arguments");
            return out;
        }
        HirExpr *re = check_expr(tc, expr->call.args[0]), *im = check_expr(tc, expr->call.args[1]);
        if (re->type->kind == HIR_TY_ERROR || im->type->kind == HIR_TY_ERROR) return out;
        if (!is_float_type(re->type) || re->type->kind != im->type->kind) {
            diag_emit(tc->diag, DIAG_ERROR, expr->span, "`__builtin_complex` needs two `float` or two `double` values",
                      "mismatched or not floating");
            return out;
        }
        out->kind = HIR_EXPR_COMPLEX;
        out->type = complex_of(tc, re->type);
        out->binary.lhs = re;
        out->binary.rhs = im;
        return out;
    }
    bool is_expect = strcmp(name, "__builtin_expect") == 0;
    if (!is_expect && strcmp(name, "__builtin_unreachable") != 0 && strcmp(name, "__builtin_trap") != 0) return NULL;
    int wanted = is_expect ? 2 : 0;
    if (expr->call.arg_count != wanted) {
        char msg[128];
        snprintf(msg, sizeof(msg), "`%s` takes %d argument%s", name, wanted, wanted == 1 ? "" : "s");
        diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "wrong number of arguments");
        return out;
    }
    if (is_expect) {
        HirExpr *value = check_expr(tc, expr->call.args[0]);
        HirExpr *hint = check_expr(tc, expr->call.args[1]);
        if (value->type->kind == HIR_TY_ERROR || hint->type->kind == HIR_TY_ERROR) return out;
        if (!is_integer_type(value->type) && value->type->kind != HIR_TY_POINTER) {
            diag_emit(tc->diag, DIAG_ERROR, expr->call.args[0]->span, "`__builtin_expect` needs an integer",
                      "not an integer");
            return out;
        }
        return coerce_value(tc, value, tc->ty_long, expr->call.args[0]->span);
    }
    InternedStr abort_name = intern_cstr(tc->interner, "abort");
    out->kind = HIR_EXPR_CALL;
    out->type = tc->ty_void;
    out->call.func_name = abort_name;
    out->call.link_name = abort_name;
    out->call.is_noreturn = true;
    return out;
}

// The gcc built-ins for atomic operations
static const struct {
    const char *name;
    HirAtomicOp op;
    int args;
} ATOMIC_BUILTINS[] = {
    { "__atomic_load_n", ATOMIC_LOAD_N, 2 },
    { "__atomic_store_n", ATOMIC_STORE_N, 3 },
    { "__atomic_exchange_n", ATOMIC_EXCHANGE_N, 3 },
    { "__atomic_compare_exchange_n", ATOMIC_CMPXCHG_N, 6 },
    { "__atomic_load", ATOMIC_LOAD, 3 },
    { "__atomic_store", ATOMIC_STORE, 3 },
    { "__atomic_exchange", ATOMIC_EXCHANGE, 4 },
    { "__atomic_compare_exchange", ATOMIC_CMPXCHG, 6 },
    { "__atomic_fetch_add", ATOMIC_FETCH_ADD, 3 }, { "__atomic_add_fetch", ATOMIC_ADD_FETCH, 3 },
    { "__atomic_fetch_sub", ATOMIC_FETCH_SUB, 3 }, { "__atomic_sub_fetch", ATOMIC_SUB_FETCH, 3 },
    { "__atomic_fetch_and", ATOMIC_FETCH_AND, 3 }, { "__atomic_and_fetch", ATOMIC_AND_FETCH, 3 },
    { "__atomic_fetch_or", ATOMIC_FETCH_OR, 3 }, { "__atomic_or_fetch", ATOMIC_OR_FETCH, 3 },
    { "__atomic_fetch_xor", ATOMIC_FETCH_XOR, 3 }, { "__atomic_xor_fetch", ATOMIC_XOR_FETCH, 3 },
    { "__atomic_fetch_nand", ATOMIC_FETCH_NAND, 3 }, { "__atomic_nand_fetch", ATOMIC_NAND_FETCH, 3 },
    { "__atomic_test_and_set", ATOMIC_TEST_AND_SET, 2 },
    { "__atomic_clear", ATOMIC_CLEAR, 2 },
    { "__atomic_thread_fence", ATOMIC_FENCE, 1 },
    { "__atomic_signal_fence", ATOMIC_SIGNAL_FENCE, 1 },
    { "__atomic_always_lock_free", ATOMIC_NONE, 2 },
    { "__atomic_is_lock_free", ATOMIC_NONE, 2 },
    { "__sync_fetch_and_add", ATOMIC_FETCH_ADD, 2 }, { "__sync_add_and_fetch", ATOMIC_ADD_FETCH, 2 },
    { "__sync_fetch_and_sub", ATOMIC_FETCH_SUB, 2 }, { "__sync_sub_and_fetch", ATOMIC_SUB_FETCH, 2 },
    { "__sync_fetch_and_and", ATOMIC_FETCH_AND, 2 }, { "__sync_and_and_fetch", ATOMIC_AND_FETCH, 2 },
    { "__sync_fetch_and_or", ATOMIC_FETCH_OR, 2 }, { "__sync_or_and_fetch", ATOMIC_OR_FETCH, 2 },
    { "__sync_fetch_and_xor", ATOMIC_FETCH_XOR, 2 }, { "__sync_xor_and_fetch", ATOMIC_XOR_FETCH, 2 },
    { "__sync_fetch_and_nand", ATOMIC_FETCH_NAND, 2 }, { "__sync_nand_and_fetch", ATOMIC_NAND_FETCH, 2 },
    { "__sync_bool_compare_and_swap", ATOMIC_BOOL_CAS, 3 },
    { "__sync_val_compare_and_swap", ATOMIC_VAL_CAS, 3 },
    { "__sync_lock_test_and_set", ATOMIC_EXCHANGE_N, 2 },
    { "__sync_lock_release", ATOMIC_RELEASE, 1 },
    { "__sync_synchronize", ATOMIC_FENCE, 0 },
};

static bool is_atomic_size(size_t size) { return size == 1 || size == 2 || size == 4 || size == 8; }

static HirType *unqualified(TypeChecker *tc, HirType *t) {
    if (!t->is_const && !t->is_atomic) return t;
    HirType *copy = ARENA_NEW(tc->arena, HirType);
    *copy = *t;
    track_incomplete(tc, copy);
    copy->is_const = false;
    copy->is_atomic = false;
    return copy;
}

static void atomic_error(TypeChecker *tc, Span span, const char *name, const char *what, const char *label) {
    char msg[200];
    snprintf(msg, sizeof(msg), "`%s` %s", name, what);
    diag_emit(tc->diag, DIAG_ERROR, span, msg, label);
}

// `__atomic_fetch_add(&n, 1, __ATOMIC_SEQ_CST)` and the others in ATOMIC_BUILTINS, on values of
// 1, 2, 4 or 8 bytes. A value argument becomes the pointed-to type. NULL for another name.
static HirExpr *check_atomic_builtin(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    InternedStr name = expr->call.callee->ident;
    int k = 0, n = (int)(sizeof(ATOMIC_BUILTINS) / sizeof(ATOMIC_BUILTINS[0]));
    while (k < n && strcmp(ATOMIC_BUILTINS[k].name, name) != 0) k++;
    if (k == n) return NULL;
    HirAtomicOp op = ATOMIC_BUILTINS[k].op;
    int want = ATOMIC_BUILTINS[k].args;
    if (expr->call.arg_count != want) {
        char what[64];
        snprintf(what, sizeof(what), "takes %d argument%s", want, want == 1 ? "" : "s");
        atomic_error(tc, expr->span, name, what, "wrong number of arguments");
        return out;
    }
    HirExpr **args = ARENA_ARRAY(tc->arena, HirExpr *, (size_t)want + 1);   // One more: never empty
    for (int i = 0; i < want; i++) {
        args[i] = check_expr(tc, expr->call.args[i]);
        if (args[i]->type->kind == HIR_TY_ERROR) return out;
    }
    bool is_sync = name[2] == 's';
    // Arguments that are memory orders, or `weak`: any integer, as an `int`
    int orders_from = op == ATOMIC_CMPXCHG_N || op == ATOMIC_CMPXCHG ? 3 : is_sync ? want : want - 1;
    if (op == ATOMIC_FENCE || op == ATOMIC_SIGNAL_FENCE) orders_from = 0;
    if (op == ATOMIC_NONE) orders_from = 2;
    for (int i = orders_from; i < want; i++) {
        if (!is_integer_type(args[i]->type)) {
            atomic_error(tc, expr->call.args[i]->span, name, "needs an integer here", "not an integer");
            return out;
        }
        args[i] = coerce_value(tc, args[i], tc->ty_int, expr->call.args[i]->span);
    }
    if (op == ATOMIC_NONE) {   // `__atomic_always_lock_free(size, p)`: whether `size` bytes are
        ConstVal v;
        const char *why;
        if (!is_integer_type(args[0]->type) || !eval_const(args[0], &v, &why)) {
            atomic_error(tc, expr->call.args[0]->span, name, "needs a constant size", "not a constant");
            return out;
        }
        out->kind = HIR_EXPR_INT_LIT;
        out->type = tc->ty_bool;
        out->int_val = is_atomic_size((size_t)v.i);
        return out;
    }
    out->kind = HIR_EXPR_CALL;
    out->type = tc->ty_void;
    out->call.func_name = name;
    out->call.link_name = name;
    out->call.args = args;
    out->call.arg_count = want;
    out->call.fixed_arg_count = want;
    out->call.atomic_op = op;
    if (op == ATOMIC_FENCE || op == ATOMIC_SIGNAL_FENCE) return out;

    // The memory it works on
    HirType *pt = args[0]->type;
    if (pt->kind != HIR_TY_POINTER || !pt->pointee || pt->pointee->kind == HIR_TY_FUNC) {
        atomic_error(tc, expr->call.args[0]->span, name, "needs a pointer to the value", "not a pointer");
        out->type = tc->ty_error;
        return out;
    }
    HirType *t = pt->pointee;
    bool is_flag = op == ATOMIC_TEST_AND_SET || op == ATOMIC_CLEAR;
    bool is_generic = op >= ATOMIC_LOAD && op <= ATOMIC_CMPXCHG;
    if (!is_flag && !is_generic) {
        bool is_bitwise = (op >= ATOMIC_FETCH_AND && op <= ATOMIC_FETCH_NAND) ||
                          (op >= ATOMIC_AND_FETCH && op <= ATOMIC_NAND_FETCH);
        bool is_ok = is_integer_type(t) || (!is_bitwise && t->kind == HIR_TY_POINTER);
        if (!is_ok) {
            atomic_error(tc, expr->call.args[0]->span, name,
                         is_bitwise ? "needs a pointer to an integer" : "needs a pointer to an integer or a pointer",
                         "it points to another type");
            out->type = tc->ty_error;
            return out;
        }
    }
    if (!is_flag && (t->kind == HIR_TY_VOID || !is_atomic_size(t->size))) {
        char what[96];
        snprintf(what, sizeof(what), "works on values of 1, 2, 4 or 8 bytes, not %zu", t->kind == HIR_TY_VOID ? 0 : t->size);
        atomic_error(tc, expr->call.args[0]->span, name, what, "unsupported size");
        out->type = tc->ty_error;
        return out;
    }
    if (op != ATOMIC_LOAD_N && op != ATOMIC_LOAD && t->is_const) {
        atomic_error(tc, expr->call.args[0]->span, name, "changes what it points to, which is `const`",
                     "a pointer to `const`");
        out->type = tc->ty_error;
        return out;
    }
    HirType *value_ty = unqualified(tc, t);
    // Adding to a pointer takes a number of bytes
    bool is_sum = op == ATOMIC_FETCH_ADD || op == ATOMIC_FETCH_SUB || op == ATOMIC_ADD_FETCH || op == ATOMIC_SUB_FETCH;
    HirType *operand_ty = is_sum && t->kind == HIR_TY_POINTER ? tc->ty_long : value_ty;
    // Value arguments, and pointers to values
    for (int i = 1; i < orders_from; i++) {
        bool is_pointer_arg = is_generic || ((op == ATOMIC_CMPXCHG_N) && i == 1);
        const AstExpr *ast = expr->call.args[i];
        if (is_pointer_arg) {
            const HirType *at = args[i]->type;
            if (at->kind != HIR_TY_POINTER || !at->pointee || at->pointee->size != t->size) {
                atomic_error(tc, ast->span, name, "needs a pointer to a value of the same size here",
                             "not such a pointer");
                out->type = tc->ty_error;
                return out;
            }
            bool is_written = i == 1 ? op != ATOMIC_STORE : op == ATOMIC_EXCHANGE && i == 2;
            if (is_written && at->pointee->is_const) {
                atomic_error(tc, ast->span, name, "writes through this pointer to `const`", "a pointer to `const`");
                out->type = tc->ty_error;
                return out;
            }
            continue;
        }
        if (!is_assignable(operand_ty, ast, args[i]->type) || (operand_ty != value_ty && !is_integer_type(args[i]->type))) {
            char tbuf[128], what[200];
            format_type_name(operand_ty, tbuf, sizeof(tbuf));
            snprintf(what, sizeof(what), "needs a value of type `%s` here", tbuf);
            atomic_error(tc, ast->span, name, what, "mismatched types");
            out->type = tc->ty_error;
            return out;
        }
        args[i] = coerce_value(tc, args[i], operand_ty, ast->span);
    }
    switch (op) {
        case ATOMIC_LOAD_N: case ATOMIC_EXCHANGE_N: case ATOMIC_VAL_CAS:
            out->type = value_ty;
            break;
        case ATOMIC_CMPXCHG_N: case ATOMIC_CMPXCHG: case ATOMIC_TEST_AND_SET: case ATOMIC_BOOL_CAS:
            out->type = tc->ty_bool;
            break;
        default:
            if (op >= ATOMIC_FETCH_ADD && op <= ATOMIC_NAND_FETCH) out->type = value_ty;
            break;
    }
    return out;
}

// `x = v`, `x op= v`, `++x` or `x++` (`yields_old`) to an `_Atomic` `x`, made an atomic
// built-in call into `out`. `op` is TOKEN_EQUAL or the compound operator; `val` has been
// checked for it. Returns `out`, with type `ty_error` after an error.
static HirExpr *atomic_update(TypeChecker *tc, HirExpr *out, HirExpr *target, HirExpr *val, TokenType op,
                              bool yields_old, Span span) {
    HirType *ty = ARENA_NEW(tc->arena, HirType);   // The value's type, without `_Atomic`
    *ty = *target->type;
    ty->is_const = false;
    ty->is_atomic = false;
    HirAtomicOp aop = ATOMIC_NONE;
    const char *name = NULL;
    bool is_int = is_integer_type(ty) && ty->kind != HIR_TY_BOOL;
    switch (op) {
        case TOKEN_EQUAL:       aop = ATOMIC_ASSIGN; name = "__atomic_store_n"; break;
        case TOKEN_PLUS_EQUAL:  aop = yields_old ? ATOMIC_FETCH_ADD : ATOMIC_ADD_FETCH; name = "__atomic_add_fetch"; break;
        case TOKEN_MINUS_EQUAL: aop = yields_old ? ATOMIC_FETCH_SUB : ATOMIC_SUB_FETCH; name = "__atomic_sub_fetch"; break;
        case TOKEN_AMP_EQUAL:   aop = ATOMIC_AND_FETCH; name = "__atomic_and_fetch"; break;
        case TOKEN_PIPE_EQUAL:  aop = ATOMIC_OR_FETCH; name = "__atomic_or_fetch"; break;
        case TOKEN_CARET_EQUAL: aop = ATOMIC_XOR_FETCH; name = "__atomic_xor_fetch"; break;
        default: break;
    }
    bool is_sum = op == TOKEN_PLUS_EQUAL || op == TOKEN_MINUS_EQUAL;
    if (aop == ATOMIC_NONE || (op != TOKEN_EQUAL && !is_int && !(is_sum && ty->kind == HIR_TY_POINTER)) ||
        (op == TOKEN_EQUAL && !is_integer_type(ty) && ty->kind != HIR_TY_POINTER)) {
        diag_emit(tc->diag, DIAG_ERROR, span,
                  op == TOKEN_EQUAL ? "an `_Atomic` `float` or `double` cannot be assigned to"
                                    : "this operator is not supported on an `_Atomic` value of this type",
                  "not supported on `_Atomic`");
        out->type = tc->ty_error;
        return out;
    }
    if (ty->kind == HIR_TY_POINTER && op != TOKEN_EQUAL) {
        // A pointer steps by elements: the count times their size, in bytes
        val = coerce_numeric(tc, val, tc->ty_long);
        HirExpr *size = ARENA_NEW(tc->arena, HirExpr);
        size->kind = HIR_EXPR_INT_LIT;
        size->type = tc->ty_long;
        size->span = span;
        size->int_val = (long long)ty->pointee->size;
        HirExpr *bytes = ARENA_NEW(tc->arena, HirExpr);
        bytes->kind = HIR_EXPR_BINARY;
        bytes->type = tc->ty_long;
        bytes->span = span;
        bytes->binary.op = TOKEN_STAR;
        bytes->binary.lhs = val;
        bytes->binary.rhs = size;
        val = bytes;
    } else {
        val = coerce_value(tc, val, ty, span);
    }
    HirExpr *addr = ARENA_NEW(tc->arena, HirExpr);
    addr->kind = HIR_EXPR_ADDR_OF;
    addr->span = target->span;
    addr->type = make_pointer_type(tc->arena, target->type, false);
    addr->unary.op = TOKEN_AMPERSAND;
    addr->unary.operand = target;
    HirExpr *order = ARENA_NEW(tc->arena, HirExpr);
    order->kind = HIR_EXPR_INT_LIT;
    order->type = tc->ty_int;
    order->span = span;
    order->int_val = 5;   // __ATOMIC_SEQ_CST
    HirExpr **args = ARENA_ARRAY(tc->arena, HirExpr *, 3);
    args[0] = addr;
    args[1] = val;
    args[2] = order;
    InternedStr fn = intern_cstr(tc->interner, name);
    out->kind = HIR_EXPR_CALL;
    out->type = ty;
    out->call.func_name = fn;
    out->call.link_name = fn;
    out->call.args = args;
    out->call.arg_count = 3;
    out->call.fixed_arg_count = 3;
    out->call.atomic_op = aop;
    return out;
}

// The operators on complex numbers
static bool is_complex_op(TokenType op) {
    return op == TOKEN_PLUS || op == TOKEN_MINUS || op == TOKEN_STAR || op == TOKEN_SLASH ||
           op == TOKEN_EQUAL_EQUAL || op == TOKEN_BANG_EQUAL;
}

// An operand of arithmetic in complex type `common`: a complex one is converted to it, and
// a real one to the type of its parts, which lets `z * 2.0` multiply each part by 2
static HirExpr *complex_operand(TypeChecker *tc, HirExpr *e, HirType *common) {
    if (is_complex_type(e->type)) return coerce_numeric(tc, e, common);
    return coerce_numeric(tc, promote_bits(tc, e), complex_elem(common));
}

// `a op b` where `a` or `b` is complex
static HirExpr *check_complex_binary(TypeChecker *tc, const AstExpr *expr, HirExpr *lhs, HirExpr *rhs,
                                     HirExpr *out) {
    TokenType op = expr->binary.op;
    if (!is_complex_op(op) || !is_arith_type(lhs->type) || !is_arith_type(rhs->type)) {
        char lbuf[128], rbuf[128], msg[320];
        format_type_name(lhs->type, lbuf, sizeof(lbuf));
        format_type_name(rhs->type, rbuf, sizeof(rbuf));
        snprintf(msg, sizeof(msg), "cannot apply `%.*s` to `%s` and `%s`", expr->span.length, expr->span.start,
                 lbuf, rbuf);
        diag_emit(tc->diag, DIAG_ERROR, expr->span, msg,
                  is_complex_op(op) ? "invalid operand types" : "complex numbers have only `+ - * / == !=`");
        return out;
    }
    HirType *common = arith_common_type(tc, lhs->type, rhs->type);
    out->kind = HIR_EXPR_BINARY;
    out->type = op == TOKEN_EQUAL_EQUAL || op == TOKEN_BANG_EQUAL ? tc->ty_int : common;
    out->binary.op = op;
    out->binary.lhs = complex_operand(tc, lhs, common);
    out->binary.rhs = complex_operand(tc, rhs, common);
    return out;
}

static HirExpr *check_va_builtin(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    InternedStr name = expr->call.callee->ident;
    bool is_start = strcmp(name, "va_start") == 0;
    bool is_copy = strcmp(name, "va_copy") == 0;
    int want = (is_start || is_copy) ? 2 : 1;
    out->type = tc->ty_void;

    if (expr->call.arg_count != want) {
        char msg[160];
        snprintf(msg, sizeof(msg), "`%s` takes %d argument(s) but %d were supplied",
                 name, want, expr->call.arg_count);
        diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "wrong number of arguments");
        out->type = tc->ty_error;
        return out;
    }

    HirExpr *ap = check_expr(tc, expr->call.args[0]);
    if (ap->type->kind == HIR_TY_ERROR) { out->type = tc->ty_error; return out; }
    if (!is_va_list_type(tc, ap->type)) {
        char msg[160];
        snprintf(msg, sizeof(msg), "first argument of `%s` must be a `va_list`", name);
        diag_emit(tc->diag, DIAG_ERROR, expr->call.args[0]->span, msg, "expected `va_list`");
        out->type = tc->ty_error;
        return out;
    }

    if (is_start) {
        HirFunction *fn = tc->current_func;
        if (!fn->is_variadic) {
            diag_emit(tc->diag, DIAG_ERROR, expr->span,
                      "`va_start` used in a function with fixed arguments",
                      "function is not declared with `...`");
            out->type = tc->ty_error;
            return out;
        }
        const AstExpr *last = expr->call.args[1];
        if (last->kind != EXPR_IDENT || fn->param_count == 0 ||
            last->ident != fn->params[fn->param_count - 1].name) {
            char msg[192];
            snprintf(msg, sizeof(msg),
                     "second argument of `va_start` must be the last named parameter `%s`",
                     fn->param_count > 0 ? fn->params[fn->param_count - 1].name : "?");
            diag_emit(tc->diag, DIAG_ERROR, last->span, msg, "not the last named parameter");
            out->type = tc->ty_error;
            return out;
        }
        out->kind = HIR_EXPR_VA_START;
        out->unary.operand = ap;
        return out;
    }

    if (is_copy) {
        HirExpr *src = check_expr(tc, expr->call.args[1]);
        if (src->type->kind == HIR_TY_ERROR) { out->type = tc->ty_error; return out; }
        if (!is_va_list_type(tc, src->type)) {
            diag_emit(tc->diag, DIAG_ERROR, expr->call.args[1]->span,
                      "second argument of `va_copy` must be a `va_list`", "expected `va_list`");
            out->type = tc->ty_error;
            return out;
        }
        out->kind = HIR_EXPR_VA_COPY;
        out->binary.lhs = ap;
        out->binary.rhs = src;
        return out;
    }

    out->kind = HIR_EXPR_VA_END;
    out->unary.operand = ap;
    return out;
}

// The type of an integer literal (C11 6.4.4.1): the first of these its value fits in.
// Unsuffixed decimal: int, long. Hex/octal: int, unsigned int, long, unsigned long.
// `u` allows only the unsigned ones, `l` starts at long. A decimal too large for `long`
// becomes `unsigned long`, as in gcc.
static HirType *int_literal_type(TypeChecker *tc, const AstExpr *expr) {
    unsigned long long v = (unsigned long long)expr->int_val;
    int flags = expr->int_lit_flags;
    bool is_u = flags & INT_LIT_UNSIGNED, is_l = flags & INT_LIT_LONG;
    bool any_sign = (flags & INT_LIT_NOT_DEC) != 0;
    if (!is_l) {
        if (!is_u && v <= INT32_MAX) return tc->ty_int;
        if ((is_u || any_sign) && v <= UINT32_MAX) return tc->ty_uint;
    }
    if (flags & INT_LIT_LONG_LONG) return !is_u && v <= INT64_MAX ? tc->ty_llong : tc->ty_ullong;
    if (!is_u && v <= INT64_MAX) return tc->ty_long;
    return tc->ty_ulong;
}

// `__float128`, vectors and `long double _Complex` (which the ABI returns in two x87
// registers) can be declared, so headers that mention them compile, but no value of them
// can be computed yet. False (and an error) for those types; `label` names the type with `%s`.
static bool reject_long_double(TypeChecker *tc, const HirType *ty, Span span, const char *label) {
    if (!ty || tc->in_dead_code) return true;
    const HirType *real = is_complex_type(ty) ? complex_elem(ty) : ty;
    bool is_complex_long = real != ty && is_long_double(real);
    if (!is_declaration_only(real) && !is_complex_long) return true;
    char name[96], msg[160], where[200];
    format_type_name(is_complex_long ? ty : real, name, sizeof(name));
    snprintf(msg, sizeof(msg), "`%s` values are not supported yet", name);
    snprintf(where, sizeof(where), label, name);
    diag_emit(tc->diag, DIAG_ERROR, span, msg, where);
    return false;
}

// The type of a member of struct or array `t` that the ABI passes in its own way (a
// `__float128` or a vector, in SSE registers): such a struct cannot be passed or returned
// by value yet. NULL if there is none.
static const HirType *special_member(const HirType *t) {
    if (t->kind == HIR_TY_FLOAT128 || t->kind == HIR_TY_VECTOR) return t;
    if (t->kind == HIR_TY_ARRAY) return special_member(t->array.elem);
    if (t->kind != HIR_TY_STRUCT || !t->struct_def->is_complete) return NULL;
    for (int i = 0; i < t->struct_def->field_count; i++) {
        const HirType *m = special_member(t->struct_def->fields[i].type);
        if (m) return m;
    }
    return NULL;
}

static bool reject_float128_struct(TypeChecker *tc, const HirType *ty, Span span, const char *label) {
    const HirType *m = ty && ty->kind == HIR_TY_STRUCT ? special_member(ty) : NULL;
    if (!m) return true;
    char name[96], msg[200];
    format_type_name(m, name, sizeof(name));
    snprintf(msg, sizeof(msg), "a struct with a `%s` inside cannot be passed by value yet", name);
    diag_emit(tc->diag, DIAG_ERROR, span, msg, label);
    return false;
}

// A struct type written before the struct was defined has no size: give it the final one
static HirType *completed_type(TypeChecker *tc, HirType *t) {
    if (t->kind != HIR_TY_STRUCT || t->size != 0 || !t->struct_def->is_complete) return t;
    HirType *copy = ARENA_NEW(tc->arena, HirType);
    *copy = *t;
    track_incomplete(tc, copy);
    copy->size = t->struct_def->size;
    copy->align = t->struct_def->align;
    return copy;
}

static HirExpr *check_expr_kind(TypeChecker *tc, const AstExpr *expr);

// A function used as a value is a pointer to it: `f`, `&f`, `*f` and `*fp` all are
static HirExpr *decay_function(TypeChecker *tc, HirExpr *e) {
    if (e->type->kind != HIR_TY_FUNC) return e;
    if (e->kind == HIR_EXPR_DEREF) return e->unary.operand;   // `*fp` is `fp` again
    e->type = make_pointer_type(tc->arena, e->type, false);
    return e;
}

static HirExpr *check_expr(TypeChecker *tc, const AstExpr *expr) {
    HirExpr *out = decay_function(tc, check_expr_kind(tc, expr));
    if (!reject_long_double(tc, out->type, expr->span, "this has type `%s`")) {
        out->type = tc->ty_error;
    }
    return out;
}

// Checks an expression whose value is not used
static HirExpr *check_discarded_expr(TypeChecker *tc, const AstExpr *expr) {
    HirExpr *e = check_expr(tc, expr);
    HirExpr *last = e;
    while (last->kind == HIR_EXPR_COMMA) last = last->binary.rhs;   // `i++, j++`
    if (last->kind == HIR_EXPR_ASSIGN) last->assign.is_unused = true;   // `i++;` needs no copy of `i`
    return e;
}

// `e` as a value: an array becomes a pointer, and `const` is only for the object it is in
static HirExpr *plain_value(TypeChecker *tc, HirExpr *e, HirType **type) {
    if (e->type->kind == HIR_TY_ARRAY) {
        HirExpr *cast = ARENA_NEW(tc->arena, HirExpr);
        cast->kind = HIR_EXPR_CAST;
        cast->span = e->span;
        cast->type = make_pointer_type(tc->arena, e->type->array.elem, false);
        cast->unary.operand = e;
        e = cast;
    }
    *type = e->type;
    if (e->type->is_const) {
        *type = ARENA_NEW(tc->arena, HirType);
        **type = *e->type;
        (*type)->is_const = false;
    }
    return e;
}

// `a, b`: evaluates `a`, then `b`, whose value it gives
static HirExpr *check_comma(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    HirExpr *lhs = check_discarded_expr(tc, expr->binary.lhs);
    HirExpr *rhs = check_expr(tc, expr->binary.rhs);
    if (lhs->type->kind == HIR_TY_ERROR || rhs->type->kind == HIR_TY_ERROR) return out;
    out->kind = HIR_EXPR_COMMA;
    rhs = plain_value(tc, rhs, &out->type);
    out->binary.op = TOKEN_COMMA;
    out->binary.lhs = lhs;
    out->binary.rhs = rhs;
    return out;
}

// `__func__`, the name of the function it is in, or one of gcc's other names for it
static bool is_func_name(TypeChecker *tc, const AstExpr *expr) {
    if (expr->kind != EXPR_IDENT || !tc->current_func || lookup_symbol(tc, expr->ident)) return false;
    return strcmp(expr->ident, "__func__") == 0 || strcmp(expr->ident, "__FUNCTION__") == 0 ||
           strcmp(expr->ident, "__PRETTY_FUNCTION__") == 0;
}

static HirExpr *check_compound(TypeChecker *tc, const AstExpr *expr, HirExpr *out);

// The number of bytes of `e` if it is a string literal or `__func__`: an array, which other
// code takes for a pointer. 0 for anything else.
static size_t literal_array_size(TypeChecker *tc, const AstExpr *e) {
    if (e->kind == EXPR_STRING_LIT) return e->str_len + 1;
    return is_func_name(tc, e) ? strlen(tc->current_func->name) + 1 : 0;
}

static HirType *resolve_typeof(TypeChecker *tc, const AstType *ast_ty, Span span) {
    if (ast_ty->type_of.type) return resolve_ast_type(tc, ast_ty->type_of.type, span);
    // Resolved once: a typedef is resolved again where it is used, and names may mean
    // something else there
    HirType *ty = ast_ty->type_of.resolved;
    if (!ty) {
        const AstExpr *e = ast_ty->type_of.expr;
        size_t length = literal_array_size(tc, e);
        if (length > 0) {
            HirType *elem = tc->ty_char;
            if (e->kind != EXPR_STRING_LIT) {
                elem = const_type(tc, elem);
            }
            ty = make_array_type(tc->arena, elem, (int)length);
        } else {
            const HirExpr *typed = check_expr_kind(tc, e);   // A function does not decay here
            ty = typed->type;
            if (typed->kind == HIR_EXPR_FIELD && typed->field.field->bit_width) {
                char msg[160];
                snprintf(msg, sizeof(msg), "cannot take the type of bit-field `%s`", typed->field.field->name);
                diag_emit(tc->diag, DIAG_ERROR, e->span, msg, "a bit-field has no type of its own");
                ty = tc->ty_error;
            }
        }
        ((AstType *)ast_ty)->type_of.resolved = ty;
    }
    return completed_type(tc, ty);
}

// `typeof(x)` in a file-scope type, before global variables are defined: finds the type of
// `x` in the declarations so far. NULL if there is none.
static HirType *early_type(TypeChecker *tc, InternedStr name, Span span) {
    for (int i = tc->early_unit ? tc->early_count - 1 : -1; i >= 0; i--) {
        const AstDecl *d = tc->early_unit->decls[i];
        if (d->name != name || (d->kind != DECL_VAR && d->kind != DECL_FUNCTION)) continue;
        if (d->kind == DECL_FUNCTION) return resolve_ast_type(tc, d->func.type, d->span);
        if (d->var.type->kind == TYPE_ARRAY && !d->var.type->array.length) {
            char msg[160];
            snprintf(msg, sizeof(msg), "the length of `%s` is not known yet in this `typeof`", name);
            diag_emit(tc->diag, DIAG_ERROR, span, msg, "write its length in its declaration");
            return tc->ty_error;
        }
        return completed_type(tc, resolve_ast_type(tc, d->var.type, d->span));
    }
    return NULL;
}

// `_Generic(expr, T: value, ...)` is the value whose type is that of `expr`. The others are
// not checked: they are often only valid for their own type.
static HirExpr *check_generic(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    const AstExpr *operand = expr->generic.operand;
    HirType *ty = tc->ty_error;
    if (operand->kind == EXPR_STRING_LIT) ty = make_pointer_type(tc->arena, tc->ty_char, false);
    else (void)plain_value(tc, promote_bits(tc, check_expr(tc, operand)), &ty);
    if (ty->kind == HIR_TY_ERROR) return out;

    const AstGenericCase *cases = expr->generic.cases, *picked = NULL, *fallback = NULL;
    HirType **types = ARENA_ARRAY(tc->arena, HirType *, (size_t)expr->generic.count + 1);
    for (int i = 0; i < expr->generic.count; i++) {
        if (!cases[i].type) {
            if (fallback) {
                diag_emit(tc->diag, DIAG_ERROR, cases[i].span, "`_Generic` has more than one `default`",
                          "second `default`");
                return out;
            }
            fallback = &cases[i];
            continue;
        }
        types[i] = resolve_ast_type(tc, cases[i].type, cases[i].span);
        if (types[i]->kind == HIR_TY_ERROR) return out;
        for (int k = 0; k < i; k++) {
            if (!cases[k].type || !same_generic_type(types[i], types[k])) continue;
            char tbuf[128], msg[256];
            format_type_name(types[i], tbuf, sizeof(tbuf));
            snprintf(msg, sizeof(msg), "`_Generic` has type `%s` twice", tbuf);
            diag_emit(tc->diag, DIAG_ERROR, cases[i].span, msg, "the same type as an earlier one");
            return out;
        }
        if (same_generic_type(types[i], ty)) picked = &cases[i];
    }
    if (!picked) picked = fallback;
    if (!picked) {
        char tbuf[128], msg[256];
        format_type_name(ty, tbuf, sizeof(tbuf));
        snprintf(msg, sizeof(msg), "`_Generic` has no value for type `%s`", tbuf);
        diag_emit(tc->diag, DIAG_ERROR, operand->span, msg, "no type matches, and there is no `default`");
        return out;
    }
    ((AstExpr *)expr)->generic.picked = picked->value;
    return check_expr_kind(tc, picked->value);
}

static HirStmt *check_stmt(TypeChecker *tc, const AstStmt *stmt);

// `({ int x = f(); x + 1; })`: a block whose value is that of its last statement
static HirExpr *check_stmt_expr(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    if (!tc->current_func) {
        diag_emit(tc->diag, DIAG_ERROR, expr->span, "a statement expression is only allowed inside a function",
                  "there is nothing to run it here");
        return out;
    }
    push_scope(tc);
    ArenaVec stmts = {0};
    const AstStmt *block = expr->stmt;
    const AstExpr *last = NULL;
    for (int i = 0; i < block->block.stmt_count; i++) {
        const AstStmt *st = block->block.stmts[i];
        // Behind the structs that it defines: `(struct S { int x; }){ 1 };`
        while (i + 1 == block->block.stmt_count && st->kind == STMT_BLOCK && st->block.is_decl_group &&
               st->block.stmt_count == 2 && st->block.stmts[0]->kind == STMT_TAGS) {
            ARENA_VEC_PUSH(tc->arena, stmts, HirStmt *) = check_stmt(tc, st->block.stmts[0]);
            st = st->block.stmts[1];
        }
        while (i + 1 == block->block.stmt_count && st->kind == STMT_LABEL && st->jump.body) {   // `done: x;`
            AstStmt *label = ARENA_NEW(tc->arena, AstStmt);
            *label = *st;
            label->jump.body = NULL;
            ARENA_VEC_PUSH(tc->arena, stmts, HirStmt *) = check_stmt(tc, label);
            st = st->jump.body;
        }
        if (i + 1 == block->block.stmt_count && st->kind == STMT_EXPR) last = st->expr_stmt.expr;
        else ARENA_VEC_PUSH(tc->arena, stmts, HirStmt *) = check_stmt(tc, st);
    }
    HirExpr *value = NULL;
    HirType *ty = tc->ty_void;
    if (last) value = plain_value(tc, promote_bits(tc, check_expr(tc, last)), &ty);
    pop_scope(tc);
    if (ty->kind == HIR_TY_ERROR) return out;

    HirStmt *body = ARENA_NEW(tc->arena, HirStmt);
    body->kind = HIR_STMT_BLOCK;
    body->span = expr->span;
    body->block.stmts = stmts.data;
    body->block.stmt_count = (int)stmts.len;
    out->kind = HIR_EXPR_STMT;
    out->type = ty;
    out->block.body = body;
    out->block.value = value;
    return out;
}

static HirExpr *check_expr_kind(TypeChecker *tc, const AstExpr *expr) {
    HirExpr *out = ARENA_NEW(tc->arena, HirExpr);
    out->span = expr->span;
    out->type = tc->ty_error;

    switch (expr->kind) {
        case EXPR_INT_LIT:
            out->kind = HIR_EXPR_INT_LIT;
            out->type = int_literal_type(tc, expr);
            out->int_val = expr->int_val;
            return out;

        case EXPR_CHAR_LIT:
            // A character constant is an `int` holding the (signed) `char` value
            out->kind = HIR_EXPR_INT_LIT;
            out->type = tc->ty_int;
            out->int_val = (signed char)expr->char_val;
            return out;

        case EXPR_FLOAT_LIT:
            out->kind = HIR_EXPR_FLOAT_LIT;
            // Unsuffixed floating literals are `double`; only `1.5f` is `float`
            out->type = expr->int_lit_flags & LIT_FLOAT ? tc->ty_float
                      : expr->int_lit_flags & LIT_LONG_DOUBLE ? tc->ty_long_double : tc->ty_double;
            if (is_long_double(out->type)) out->ld_val = expr->ld_val;
            else out->float_val = out->type == tc->ty_float ? (float)expr->float_val : expr->float_val;
            if (expr->int_lit_flags & LIT_IMAGINARY) {   // `2.0i` is `0.0 + 2.0i`
                HirExpr *zero = ARENA_NEW(tc->arena, HirExpr);
                *zero = *out;
                if (is_long_double(out->type)) zero->ld_val = ld_make(0.0L);
                else zero->float_val = 0.0;
                HirExpr *im = ARENA_NEW(tc->arena, HirExpr);
                *im = *out;
                out->kind = HIR_EXPR_COMPLEX;
                out->type = complex_of(tc, im->type);
                out->binary.lhs = zero;
                out->binary.rhs = im;
            }
            return out;

        case EXPR_LABEL_ADDR: {   // gcc's `&&label`: a `void *` that `goto *` takes
            if (!tc->current_func) {
                diag_emit(tc->diag, DIAG_ERROR, expr->span, "`&&label` can only be used in a function", "outside one");
                return out;
            }
            Label *label = find_label(tc, expr->ident, expr->span);
            if (!label->symbol) {
                char sym[256];
                snprintf(sym, sizeof(sym), ".L_%s_label_%s", tc->current_func->name, expr->ident);
                label->symbol = intern_cstr(tc->interner, sym);
            }
            out->kind = HIR_EXPR_LABEL_ADDR;
            out->type = make_pointer_type(tc->arena, tc->ty_void, false);
            out->var.name = expr->ident;
            out->var.link_name = label->symbol;
            return out;
        }

        case EXPR_COMPLEX_PART: {
            // gcc's `__real__ z` and `__imag__ z`: a part of a complex number, an lvalue if
            // `z` is one. Of a real number, the number itself and 0.
            bool is_imag = expr->int_lit_flags & LIT_IMAGINARY;
            HirExpr *operand = check_expr(tc, expr->unary.operand);
            if (operand->type->kind == HIR_TY_ERROR) return out;
            if (is_complex_type(operand->type)) {
                HirField *part = &operand->type->struct_def->fields[is_imag];
                out->kind = HIR_EXPR_FIELD;
                out->type = part->type;
                if (operand->type->is_const) out->type = const_type(tc, part->type);
                out->is_lvalue = operand->is_lvalue;
                out->field.base = operand;
                out->field.field = part;
                return out;
            }
            if (!is_numeric_type(operand->type)) {
                char tbuf[128], msg[256];
                format_type_name(operand->type, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg), "`%s` needs a number, not `%s`", is_imag ? "__imag__" : "__real__", tbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "not a number");
                return out;
            }
            if (!is_imag) return operand;
            HirExpr *zero = ARENA_NEW(tc->arena, HirExpr);
            zero->kind = HIR_EXPR_INT_LIT;
            zero->span = expr->span;
            zero->type = tc->ty_int;
            out->kind = HIR_EXPR_COMMA;   // `x` is still evaluated
            out->binary.lhs = operand;
            out->binary.rhs = coerce_numeric(tc, zero, promote(tc, operand->type));
            out->type = out->binary.rhs->type;
            return out;
        }

        case EXPR_STRING_LIT:
            out->kind = HIR_EXPR_STRING_LIT;
            out->type = make_pointer_type(tc->arena, tc->ty_char, true);
            out->str_val = expr->str_val;
            out->str_len = expr->str_len;
            return out;

        case EXPR_IDENT: {
            Symbol *sym = lookup_symbol(tc, expr->ident);
            if (!sym && is_func_name(tc, expr)) {
                out->kind = HIR_EXPR_STRING_LIT;
                out->type = make_pointer_type(tc->arena, tc->ty_char, true);
                out->str_val = tc->current_func->name;
                out->str_len = strlen(out->str_val);
                return out;
            }
            HirType *early = sym ? NULL : early_type(tc, expr->ident, expr->span);
            if (early) {   // Only its type is used
                out->kind = HIR_EXPR_VAR;
                out->type = early;
                out->is_lvalue = true;
                out->var.name = out->var.link_name = expr->ident;
                out->var.is_global = true;
                return out;
            }
            if (!sym) {
                char msg[128];
                snprintf(msg, sizeof(msg), "cannot find value `%s` in this scope", expr->ident);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "not found in this scope");
                return out;
            }
            if (sym->kind == SYM_ENUMERATOR) {
                out->kind = HIR_EXPR_INT_LIT;
                out->type = sym->type;
                out->int_val = sym->enum_val;
                return out;
            }
            if (sym->kind == SYM_FUNC) {
                out->kind = HIR_EXPR_FUNC;
                out->type = sym->type;
                out->var.name = sym->func_def->name;   // An alias's target
                out->var.link_name = sym->func_def->link_name;
                return out;
            }
            out->kind = HIR_EXPR_VAR;
            out->type = sym->type;
            out->is_lvalue = (sym->kind == SYM_VAR && sym->type->kind != HIR_TY_ARRAY);
            out->var.name = sym->name;
            out->var.local_id = sym->local_id;
            out->var.link_name = sym->link_name;
            out->var.is_global = sym->is_global;
            out->var.is_thread_local = sym->is_thread_local;
            return out;
        }

        case EXPR_UNARY: {
            bool is_addr = expr->unary.op == TOKEN_AMPERSAND;
            HirExpr *operand = is_addr ? check_expr_kind(tc, expr->unary.operand) : check_expr(tc, expr->unary.operand);
            if (operand->type->kind == HIR_TY_ERROR) return out;

            if (is_addr) {
                // `&q.x` of a `long double` or `__float128` member computes no value of it
                if (operand->type->kind == HIR_TY_FUNC) return decay_function(tc, operand);
                if (operand->kind == HIR_EXPR_FIELD && operand->field.field->bit_width) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "cannot take the address of bit-field `%s`", operand->field.field->name);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "it may not start at a byte");
                    return out;
                }
                if (!operand->is_lvalue && operand->type->kind != HIR_TY_ARRAY) {
                    diag_emit(tc->diag, DIAG_ERROR, expr->span,
                              "cannot take address of temporary rvalue expression",
                              "not an lvalue");
                    return out;
                }
                out->kind = HIR_EXPR_ADDR_OF;
                out->type = make_pointer_type(tc->arena, operand->type, false);
                out->unary.op = TOKEN_AMPERSAND;
                out->unary.operand = operand;
                // `&((T *)0)->m`, an old way to write `offsetof(T, m)`: the address is the
                // member's offset, and nothing is read, as gcc has it
                size_t offset = 0;
                const HirExpr *base = operand;
                for (; base->kind == HIR_EXPR_FIELD; base = base->field.base) offset += base->field.field->offset;
                if (base != operand && base->kind == HIR_EXPR_DEREF) {
                    const HirExpr *ptr = base->unary.operand;
                    while (ptr->kind == HIR_EXPR_CAST && ptr->type->kind == HIR_TY_POINTER) ptr = ptr->unary.operand;
                    if (ptr->kind == HIR_EXPR_INT_LIT && ptr->int_val == 0) {
                        out->kind = HIR_EXPR_INT_LIT;
                        out->int_val = (long long)offset;
                    }
                }
                return out;
            }

            if (expr->unary.op == TOKEN_STAR) {
                if (operand->type->kind != HIR_TY_POINTER && operand->type->kind != HIR_TY_ARRAY) {
                    char ty_buf[128], msg[256];
                    format_type_name(operand->type, ty_buf, sizeof(ty_buf));
                    snprintf(msg, sizeof(msg), "type `%s` cannot be dereferenced", ty_buf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "cannot dereference non-pointer");
                    return out;
                }
                if (operand->type->kind == HIR_TY_POINTER && is_incomplete(operand->type->pointee) &&
                    !is_func_ptr(operand->type)) {
                    report_incomplete(tc, operand->type->pointee, expr->span, "cannot dereference this pointer");
                    return out;
                }
                HirType *pointee = (operand->type->kind == HIR_TY_ARRAY)
                                       ? operand->type->array.elem
                                       : operand->type->pointee;
                out->kind = HIR_EXPR_DEREF;
                out->type = pointee;
                out->is_lvalue = true;
                out->unary.op = TOKEN_STAR;
                out->unary.operand = operand;
                return out;
            }

            if (is_complex_type(operand->type)) {
                TokenType op = expr->unary.op;
                if (op == TOKEN_BANG) {
                    operand = truth_value(tc, operand);
                } else if (op == TOKEN_MINUS || op == TOKEN_PLUS || op == TOKEN_TILDE) {
                    // `~z` is gcc's complex conjugate
                    out->kind = HIR_EXPR_UNARY;
                    out->type = complex_of(tc, complex_elem(operand->type));
                    out->unary.op = op;
                    out->unary.operand = operand;
                    return out;
                }
            }

            if (expr->unary.op == TOKEN_BANG && (is_wide_int(operand->type) || is_long_double(operand->type))) {
                operand = truth_value(tc, operand);
            }
            if (expr->unary.op == TOKEN_TILDE) {
                if (!is_int_operand(operand->type)) {
                    char ty_buf[128], msg[256];
                    format_type_name(operand->type, ty_buf, sizeof(ty_buf));
                    snprintf(msg, sizeof(msg), "cannot apply `~` to type `%s`", ty_buf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "operand must be an integer");
                    return out;
                }
                operand = promote_bits(tc, operand);
                out->kind = HIR_EXPR_UNARY;
                out->type = promote(tc, operand->type);
                out->unary.op = TOKEN_TILDE;
                out->unary.operand = coerce_numeric(tc, operand, out->type);
                return out;
            }

            bool bang_on_ptr = expr->unary.op == TOKEN_BANG && operand->type->kind == HIR_TY_POINTER;
            if (!is_numeric_type(operand->type) && !bang_on_ptr) {
                char ty_buf[128], msg[256];
                format_type_name(operand->type, ty_buf, sizeof(ty_buf));
                snprintf(msg, sizeof(msg), "cannot apply unary operator to type `%s`", ty_buf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "invalid operand type");
                return out;
            }

            if (expr->unary.op == TOKEN_PLUS) {   // `+c`: only promotes, and is no lvalue
                operand = promote_bits(tc, operand);
                HirType *ty = promote(tc, operand->type);
                operand = coerce_numeric(tc, operand, ty);
                if (!operand->is_lvalue) return operand;
                out->kind = HIR_EXPR_CAST;
                out->type = ty;
                out->unary.operand = operand;
                return out;
            }

            out->kind = HIR_EXPR_UNARY;
            out->unary.op = expr->unary.op;
            if (expr->unary.op == TOKEN_BANG) {
                // Tested against zero in the operand's own type
                out->type = tc->ty_int;
                out->unary.operand = operand;
            } else {
                // `-c` on a `char` is an `int`, as is `-us` on an `unsigned short`
                operand = promote_bits(tc, operand);
                out->type = promote(tc, operand->type);
                out->unary.operand = coerce_numeric(tc, operand, out->type);
            }
            return out;
        }

        case EXPR_INC_DEC: {
            HirExpr *target = check_expr(tc, expr->inc_dec.target);
            if (target->type->kind == HIR_TY_ERROR) return out;
            if (!target->is_lvalue) {
                diag_emit(tc->diag, DIAG_ERROR, expr->inc_dec.target->span,
                          "cannot increment/decrement non-lvalue expression", "invalid target");
                return out;
            }
            if (target->type->is_const) {
                diag_emit(tc->diag, DIAG_ERROR, expr->inc_dec.target->span,
                          "cannot assign to `const`-qualified variable", "cannot mutate const");
                return out;
            }
            if (!is_numeric_type(target->type) && target->type->kind != HIR_TY_POINTER) {
                diag_emit(tc->diag, DIAG_ERROR, expr->span,
                          "cannot apply `++`/`--` to this type", "invalid operand type");
                return out;
            }
            if (target->type->kind == HIR_TY_POINTER && is_incomplete(target->type->pointee)) {
                report_incomplete(tc, target->type->pointee, expr->span, "pointer arithmetic needs the size");
                return out;
            }
            HirExpr *one = ARENA_NEW(tc->arena, HirExpr);
            one->kind = HIR_EXPR_INT_LIT;
            one->type = tc->ty_int;
            one->span = expr->span;
            one->int_val = 1;
            if (target->type->is_atomic) {
                TokenType step = expr->inc_dec.op == TOKEN_PLUS_PLUS ? TOKEN_PLUS_EQUAL : TOKEN_MINUS_EQUAL;
                return atomic_update(tc, out, target, one, step, !expr->inc_dec.is_prefix, expr->span);
            }
            // A `_Bool` is stepped as an `int`, then converted back: `b++` always gives 1
            if (target->type->kind != HIR_TY_BOOL) one = coerce_numeric(tc, one, target->type);

            out->kind = HIR_EXPR_ASSIGN;
            out->type = target->type;
            out->assign.op = (expr->inc_dec.op == TOKEN_PLUS_PLUS) ? TOKEN_PLUS_EQUAL : TOKEN_MINUS_EQUAL;
            out->assign.target = target;
            out->assign.value = one;
            out->assign.yields_old = !expr->inc_dec.is_prefix;
            out->assign.is_step = true;
            return out;
        }

        case EXPR_BINARY: {
            if (expr->binary.op == TOKEN_COMMA) return check_comma(tc, expr, out);
            HirExpr *lhs = check_expr(tc, expr->binary.lhs);
            HirExpr *rhs = check_expr(tc, expr->binary.rhs);
            if (lhs->type->kind == HIR_TY_ERROR || rhs->type->kind == HIR_TY_ERROR) return out;

            TokenType op = expr->binary.op;
            if (op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) {
                lhs = truth_value(tc, lhs);
                rhs = truth_value(tc, rhs);
            }
            if (is_complex_type(lhs->type) || is_complex_type(rhs->type)) return check_complex_binary(tc, expr, lhs, rhs, out);

            if (op == TOKEN_EQUAL_EQUAL || op == TOKEN_BANG_EQUAL) {
                bool mixes_bool = (lhs->type->kind == HIR_TY_BOOL && is_address_type(rhs->type)) ||
                                  (rhs->type->kind == HIR_TY_BOOL && is_address_type(lhs->type));
                if (mixes_bool ||
                    (!is_assignable(lhs->type, expr->binary.rhs, rhs->type) &&
                     !is_assignable(rhs->type, expr->binary.lhs, lhs->type))) {
                    char lbuf[128], rbuf[128], msg[320];
                    format_type_name(lhs->type, lbuf, sizeof(lbuf));
                    format_type_name(rhs->type, rbuf, sizeof(rbuf));
                    snprintf(msg, sizeof(msg), "cannot compare `%s` with `%s`", lbuf, rbuf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "mismatched types in comparison");
                    return out;
                }
                if (is_numeric_type(lhs->type) && is_numeric_type(rhs->type)) {
                    HirType *common = arith_common_type(tc, lhs->type, rhs->type);
                    lhs = coerce_numeric(tc, lhs, common);
                    rhs = coerce_numeric(tc, rhs, common);
                }
                out->kind = HIR_EXPR_BINARY;
                out->type = tc->ty_int;
                out->binary.op = op;
                out->binary.lhs = lhs;
                out->binary.rhs = rhs;
                return out;
            }

            // `p - q`, and `p < q`: two pointers into the same array
            bool is_order = op == TOKEN_LT || op == TOKEN_LT_EQUAL || op == TOKEN_GT || op == TOKEN_GT_EQUAL;
            if ((op == TOKEN_MINUS || is_order) && is_address_type(lhs->type) && is_address_type(rhs->type)) {
                const HirType *a = pointed_type(lhs->type), *b = pointed_type(rhs->type);
                bool either_void = a->kind == HIR_TY_VOID || b->kind == HIR_TY_VOID;
                if (!types_equal(a, b) && !(is_order && either_void)) {
                    char lbuf[128], rbuf[128], msg[320];
                    format_type_name(lhs->type, lbuf, sizeof(lbuf));
                    format_type_name(rhs->type, rbuf, sizeof(rbuf));
                    snprintf(msg, sizeof(msg), "cannot %s `%s` and `%s`", is_order ? "order" : "subtract", lbuf, rbuf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "the pointers have different types");
                    return out;
                }
                if (!is_order && is_incomplete(a)) {
                    report_incomplete(tc, a, expr->span, "pointer arithmetic needs the size");
                    return out;
                }
                if (!is_order && a->size == 0 && a->kind != HIR_TY_VOID) {
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, "cannot subtract pointers to a type of size zero",
                              "every element has the same address");
                    return out;
                }
                out->kind = HIR_EXPR_BINARY;
                out->type = is_order ? tc->ty_int : tc->ty_long;   // `ptrdiff_t`
                out->binary.op = op;
                out->binary.lhs = lhs;
                out->binary.rhs = rhs;
                return out;
            }

            // `p + n` with an `__int128` `n` moves by its low 64 bits, as in gcc
            if ((op == TOKEN_PLUS || op == TOKEN_MINUS) && is_address_type(lhs->type) && is_wide_int(rhs->type)) {
                rhs = coerce_numeric(tc, rhs, tc->ty_long);
            }
            if (op == TOKEN_PLUS && is_address_type(rhs->type) && is_wide_int(lhs->type)) {
                lhs = coerce_numeric(tc, lhs, tc->ty_long);
            }
            // `int + ptr` is `ptr + int`
            if (op == TOKEN_PLUS && is_integer_type(lhs->type) &&
                (rhs->type->kind == HIR_TY_POINTER || rhs->type->kind == HIR_TY_ARRAY)) {
                HirExpr *ptr = rhs;
                rhs = lhs;
                lhs = ptr;
            }

            // Pointer/array arithmetic: `ptr + int` or `arr + int`
            if ((op == TOKEN_PLUS || op == TOKEN_MINUS) &&
                (lhs->type->kind == HIR_TY_POINTER || lhs->type->kind == HIR_TY_ARRAY) &&
                is_integer_type(rhs->type)) {
                HirType *ptr_ty = (lhs->type->kind == HIR_TY_ARRAY)
                                      ? make_pointer_type(tc->arena, lhs->type->array.elem, false)
                                      : lhs->type;
                if (is_incomplete(ptr_ty->pointee)) {
                    report_incomplete(tc, ptr_ty->pointee, expr->span, "pointer arithmetic needs the size");
                    return out;
                }
                out->kind = HIR_EXPR_BINARY;
                out->type = ptr_ty;
                out->binary.op = op;
                out->binary.lhs = lhs;
                out->binary.rhs = rhs;
                return out;
            }

            if (is_integer_only_op(op) &&
                (!is_int_operand(lhs->type) || !is_int_operand(rhs->type))) {
                char lbuf[128], rbuf[128], msg[320];
                format_type_name(lhs->type, lbuf, sizeof(lbuf));
                format_type_name(rhs->type, rbuf, sizeof(rbuf));
                snprintf(msg, sizeof(msg), "cannot apply `%.*s` to `%s` and `%s`",
                         expr->span.length, expr->span.start, lbuf, rbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "operands must be integers");
                return out;
            }

            // `p && q`, `!p || n`: pointers are truth values (non-null) like numbers
            if ((op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) &&
                (is_numeric_type(lhs->type) || lhs->type->kind == HIR_TY_POINTER) &&
                (is_numeric_type(rhs->type) || rhs->type->kind == HIR_TY_POINTER)) {
                out->kind = HIR_EXPR_BINARY;
                out->type = tc->ty_int;
                out->binary.op = op;
                out->binary.lhs = lhs;
                out->binary.rhs = rhs;
                return out;
            }

            if (!is_numeric_type(lhs->type) || !is_numeric_type(rhs->type)) {
                char lbuf[128], rbuf[128], msg[320];
                format_type_name(lhs->type, lbuf, sizeof(lbuf));
                format_type_name(rhs->type, rbuf, sizeof(rbuf));
                snprintf(msg, sizeof(msg), "cannot apply binary operator to `%s` and `%s`", lbuf, rbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "invalid operand types");
                return out;
            }

            lhs = promote_bits(tc, lhs);
            rhs = promote_bits(tc, rhs);
            out->kind = HIR_EXPR_BINARY;
            if (op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) {
                // Each side is tested against zero in its own type
                out->type = tc->ty_int;
            } else if (op == TOKEN_LSHIFT || op == TOKEN_RSHIFT) {
                // Each operand is promoted on its own; the result has the left one's type
                out->type = promote(tc, lhs->type);
                lhs = coerce_numeric(tc, lhs, out->type);
                rhs = coerce_numeric(tc, rhs, promote(tc, rhs->type));
            } else {
                HirType *common = arith_common_type(tc, lhs->type, rhs->type);
                lhs = coerce_numeric(tc, lhs, common);
                rhs = coerce_numeric(tc, rhs, common);
                bool is_relational = op == TOKEN_LT || op == TOKEN_LT_EQUAL ||
                                     op == TOKEN_GT || op == TOKEN_GT_EQUAL;
                out->type = is_relational ? tc->ty_int : common;
            }
            out->binary.op = op;
            out->binary.lhs = lhs;
            out->binary.rhs = rhs;
            return out;
        }

        case EXPR_CONDITIONAL: {
            const AstExpr *then_ast = expr->conditional.then_expr, *else_ast = expr->conditional.else_expr;
            HirExpr *cond = truth_value(tc, check_expr(tc, expr->conditional.cond));
            // <math.h> picks a function by type: `sizeof(x) == sizeof(double) ? __isnan(x) : __isnanl(x)`
            ConstVal picked;
            const char *why = NULL;
            int known = 0;
            if (is_numeric_type(cond->type) && eval_const(cond, &picked, &why)) {
                known = const_is_true(picked) ? 1 : 2;
            }
            tc->in_dead_code += known == 2;
            HirExpr *a = check_expr(tc, then_ast);
            tc->in_dead_code += (known == 1) - (known == 2);
            HirExpr *b = check_expr(tc, else_ast);
            tc->in_dead_code -= known == 1;
            if (cond->type->kind == HIR_TY_STRUCT || cond->type->kind == HIR_TY_VOID) {
                diag_emit(tc->diag, DIAG_ERROR, expr->conditional.cond->span,
                          "`?:` condition must be a scalar (integer, float, or pointer)",
                          "invalid condition type");
                return out;
            }
            if (cond->type->kind == HIR_TY_ERROR || a->type->kind == HIR_TY_ERROR ||
                b->type->kind == HIR_TY_ERROR) return out;

            a = promote_bits(tc, a);
            b = promote_bits(tc, b);
            HirType *aty = a->type, *bty = b->type, *common = NULL;
            if (aty->kind == HIR_TY_ARRAY) aty = make_pointer_type(tc->arena, aty->array.elem, false);
            if (bty->kind == HIR_TY_ARRAY) bty = make_pointer_type(tc->arena, bty->array.elem, false);
            if (is_arith_type(aty) && is_arith_type(bty)) {
                common = arith_common_type(tc, aty, bty);
            } else if (aty->kind == HIR_TY_POINTER && is_null_constant(else_ast)) {
                common = aty;   // `c ? p : NULL`
            } else if (bty->kind == HIR_TY_POINTER && is_null_constant(then_ast)) {
                common = bty;
            } else if (aty->kind == HIR_TY_POINTER && bty->kind == HIR_TY_POINTER) {
                // `void *` with `T *` gives `void *`; `const` on either side is kept
                HirType *to = bty->pointee->kind == HIR_TY_VOID ? bty->pointee : aty->pointee;
                bool mixes_func = is_func_ptr(aty) != is_func_ptr(bty);
                if (types_equal(aty, bty) || (to->kind == HIR_TY_VOID && !mixes_func)) {
                    if (!to->is_const && (is_ptr_to_const(aty) || is_ptr_to_const(bty))) {
                        HirType *copy = ARENA_NEW(tc->arena, HirType);
                        *copy = *to;
                        track_incomplete(tc, copy);
                        copy->is_const = true;
                        to = copy;
                    }
                    common = make_pointer_type(tc->arena, to, false);
                }
            } else if (types_equal(aty, bty)) {
                common = aty;   // The same struct, or both `void`
            }
            if (!common) {
                char abuf[128], bbuf[128], msg[320];
                format_type_name(aty, abuf, sizeof(abuf));
                format_type_name(bty, bbuf, sizeof(bbuf));
                snprintf(msg, sizeof(msg), "the arms of `?:` have different types: `%s` and `%s`", abuf, bbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "no common type");
                return out;
            }
            if (common->is_const) {   // The result is a value, not the `const` object
                HirType *copy = ARENA_NEW(tc->arena, HirType);
                *copy = *common;
                track_incomplete(tc, copy);
                copy->is_const = false;
                common = copy;
            }
            out->kind = HIR_EXPR_CONDITIONAL;
            out->type = common;
            out->conditional.cond = cond;
            out->conditional.known = known;
            out->conditional.then_expr = coerce_value(tc, a, common, then_ast->span);
            out->conditional.else_expr = coerce_value(tc, b, common, else_ast->span);
            return out;
        }

        case EXPR_ASSIGN: {
            HirExpr *target = check_expr(tc, expr->assign.target);
            HirExpr *val = check_expr(tc, expr->assign.value);
            if (target->type->kind == HIR_TY_ERROR || val->type->kind == HIR_TY_ERROR) return out;

            if (!target->is_lvalue) {
                diag_emit(tc->diag, DIAG_ERROR, expr->assign.target->span,
                          "cannot assign to non-lvalue expression", "invalid assignment target");
                return out;
            }

            if (target->type->is_const) {
                diag_emit(tc->diag, DIAG_ERROR, expr->assign.target->span,
                          "cannot assign to `const`-qualified variable", "cannot mutate const");
                return out;
            }
            if (has_const_member(target->type)) {
                diag_emit(tc->diag, DIAG_ERROR, expr->assign.target->span,
                          "cannot assign to a struct with a `const` member", "this would overwrite it");
                return out;
            }

            if (expr->assign.op != TOKEN_EQUAL && (is_complex_type(target->type) || is_complex_type(val->type))) {
                TokenType bin = compound_assign_binop(expr->assign.op);
                if (!is_complex_op(bin) || bin == TOKEN_EQUAL_EQUAL || !is_arith_type(target->type) ||
                    !is_arith_type(val->type)) {
                    char tbuf[128], vbuf[128], msg[320];
                    format_type_name(target->type, tbuf, sizeof(tbuf));
                    format_type_name(val->type, vbuf, sizeof(vbuf));
                    snprintf(msg, sizeof(msg), "cannot apply `%.*s` to `%s` and `%s`",
                             expr->span.length, expr->span.start, tbuf, vbuf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "complex numbers have only `+ - * /`");
                    return out;
                }
                // Computed in the common type, where a real value stays real: `z *= 2.0`
                // multiplies each part by 2
                out->assign.op_type = arith_common_type(tc, value_type(tc, target), val->type);
                val = complex_operand(tc, val, out->assign.op_type);
            } else if (expr->assign.op != TOKEN_EQUAL) {
                // Compound assignment `t op= v` is valid when `t op v` is
                TokenType bin = compound_assign_binop(expr->assign.op);
                bool ok;
                if (is_integer_only_op(bin)) {
                    ok = is_int_operand(target->type) && is_int_operand(val->type);
                } else if ((bin == TOKEN_PLUS || bin == TOKEN_MINUS) &&
                           target->type->kind == HIR_TY_POINTER) {
                    ok = is_integer_type(val->type);
                    if (ok && is_incomplete(target->type->pointee)) {
                        report_incomplete(tc, target->type->pointee, expr->span, "pointer arithmetic needs the size");
                        return out;
                    }
                } else {
                    ok = is_numeric_type(target->type) && is_numeric_type(val->type);
                }
                if (!ok) {
                    char tbuf[128], vbuf[128], msg[320];
                    format_type_name(target->type, tbuf, sizeof(tbuf));
                    format_type_name(val->type, vbuf, sizeof(vbuf));
                    snprintf(msg, sizeof(msg), "cannot apply `%.*s` to `%s` and `%s`",
                             expr->span.length, expr->span.start, tbuf, vbuf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "invalid operand types");
                    return out;
                }
                // `t op= v` computes `t op v` in the common type; MIR converts back to `t`'s type.
                // A shift is computed in `t`'s promoted type, and only the count's value
                // matters, so the count is converted to that type.
                val = promote_bits(tc, val);
                HirType *target_ty = bit_field_value_type(tc, bit_field_of(target));
                if (!target_ty) target_ty = target->type;
                if (bin == TOKEN_LSHIFT || bin == TOKEN_RSHIFT) {
                    val = coerce_numeric(tc, val, promote(tc, target_ty));
                } else if (is_numeric_type(target->type) && is_numeric_type(val->type)) {
                    val = coerce_numeric(tc, val, arith_common_type(tc, target_ty, val->type));
                }
            } else if (!is_assignable(target->type, expr->assign.value, val->type)) {
                char tbuf[128], vbuf[128], msg[320];
                format_type_name(target->type, tbuf, sizeof(tbuf));
                format_type_name(val->type, vbuf, sizeof(vbuf));
                snprintf(msg, sizeof(msg), "mismatched types: expected `%s`, found `%s`", tbuf, vbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->assign.value->span, msg, "incompatible type");
                return out;
            } else {
                val = coerce_value(tc, val, target->type, expr->assign.value->span);
            }
            if (target->type->is_atomic) return atomic_update(tc, out, target, val, expr->assign.op, false, expr->span);

            out->kind = HIR_EXPR_ASSIGN;
            out->type = target->type;
            out->assign.op = expr->assign.op;
            out->assign.target = target;
            out->assign.value = val;
            return out;
        }

        case EXPR_MEMBER: {
            HirExpr *obj = check_expr(tc, expr->member.object);
            if (obj->type->kind == HIR_TY_ERROR) return out;

            HirType *struct_ty = obj->type;

            if (expr->member.is_arrow) {
                if (!is_address_type(obj->type) || pointed_type(obj->type)->kind != HIR_TY_STRUCT) {
                    char tbuf[128], msg[256];
                    format_type_name(obj->type, tbuf, sizeof(tbuf));
                    snprintf(msg, sizeof(msg),
                             "cannot apply `->` operator to type `%s` (expected pointer to struct)", tbuf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->member.object->span, msg, "not a struct pointer");
                    return out;
                }
                HirExpr *deref = ARENA_NEW(tc->arena, HirExpr);
                deref->kind = HIR_EXPR_DEREF;
                deref->span = expr->member.object->span;
                deref->type = obj->type->kind == HIR_TY_ARRAY ? obj->type->array.elem : obj->type->pointee;
                deref->is_lvalue = true;
                deref->unary.op = TOKEN_STAR;
                deref->unary.operand = obj;
                obj = deref;
                struct_ty = deref->type;
            } else if (obj->type->kind != HIR_TY_STRUCT) {
                char tbuf[128], msg[256];
                format_type_name(obj->type, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg),
                         "request for member `%s` in something not a structure (`%s`)",
                         expr->member.field, tbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "not a struct");
                return out;
            }

            HirStructDef *sdef = struct_ty->struct_def;
            if (!sdef->is_complete) {
                report_incomplete(tc, struct_ty, expr->member.object->span, "its members are not known here");
                return out;
            }
            HirField *matched_field = find_member(sdef, expr->member.field);
            if (!matched_field) {
                char msg[256];
                snprintf(msg, sizeof(msg), "no field `%s` on type `struct %s`",
                         expr->member.field, sdef->name);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "unknown field");
                return out;
            }

            // Step into the anonymous members that hold it
            while (!matched_field->name) {
                HirExpr *inner = ARENA_NEW(tc->arena, HirExpr);
                inner->kind = HIR_EXPR_FIELD;
                inner->span = expr->span;
                inner->type = member_type(tc, obj->type, matched_field);
                inner->is_lvalue = obj->is_lvalue;
                inner->field.base = obj;
                inner->field.field = matched_field;
                obj = inner;
                matched_field = find_member(matched_field->type->struct_def, expr->member.field);
            }

            out->kind = HIR_EXPR_FIELD;
            out->type = member_type(tc, obj->type, matched_field);
            out->is_lvalue = obj->is_lvalue;
            out->field.base = obj;
            out->field.field = matched_field;
            return out;
        }

        case EXPR_CALL: {
            const AstExpr *callee_ast = expr->call.callee;
            if (callee_ast->kind == EXPR_IDENT && !lookup_symbol(tc, callee_ast->ident)) {
                InternedStr name = callee_ast->ident;
                if (strcmp(name, "va_start") == 0 || strcmp(name, "va_end") == 0 || strcmp(name, "va_copy") == 0) {
                    return check_va_builtin(tc, expr, out);
                }
                if (strncmp(name, "__builtin_", 10) == 0) {
                    HirExpr *done = check_gnu_builtin(tc, expr, out);
                    if (done) return done;
                }
                if (strncmp(name, "__atomic_", 9) == 0 || strncmp(name, "__sync_", 7) == 0) {
                    HirExpr *done = check_atomic_builtin(tc, expr, out);
                    if (done) return done;
                }
                // `__builtin_memcpy(...)` is `memcpy(...)`
                if (pp_is_library_builtin(name, strlen(name))) {
                    InternedStr lib = intern_cstr(tc->interner, name + 10);
                    Symbol *sym = lookup_symbol(tc, lib);
                    if (sym && sym->func_def) {
                        AstExpr *callee = ARENA_NEW(tc->arena, AstExpr);
                        *callee = *callee_ast;
                        callee->ident = lib;
                        AstExpr *call = ARENA_NEW(tc->arena, AstExpr);
                        *call = *expr;
                        call->call.callee = callee;
                        return check_expr_kind(tc, call);
                    }
                    char msg[160], label[96];
                    snprintf(msg, sizeof(msg), "`%s` is `%s`, which is not declared here", name, lib);
                    snprintf(label, sizeof(label), "declare `%s`, or include the header that does", lib);
                    diag_emit(tc->diag, DIAG_ERROR, callee_ast->span, msg, label);
                    return out;
                }
                char msg[128];
                snprintf(msg, sizeof(msg), "cannot find function `%s` in this scope", name);
                diag_emit(tc->diag, DIAG_ERROR, callee_ast->span, msg, "undeclared function");
                return out;
            }

            // Always a pointer here: a function's own name has become one
            HirExpr *callee = check_expr(tc, callee_ast);
            if (callee->type->kind == HIR_TY_ERROR) return out;
            if (!is_func_ptr(callee->type)) {
                char tbuf[128], msg[256];
                format_type_name(callee->type, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg), "cannot call a value of type `%s`", tbuf);
                diag_emit(tc->diag, DIAG_ERROR, callee_ast->span, msg, "not a function or a pointer to one");
                return out;
            }
            const HirType *fn = callee->type->pointee;
            int param_count = fn->func.param_count;
            if (expr->call.arg_count != param_count &&
                !(fn->func.is_variadic && expr->call.arg_count > param_count)) {
                char msg[160];
                snprintf(msg, sizeof(msg),
                         "this function takes %s%d argument(s) but %d argument(s) were supplied",
                         fn->func.is_variadic ? "at least " : "", param_count, expr->call.arg_count);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "wrong number of arguments");
                return out;
            }
            HirType *ret = fn->func.ret;
            if (!reject_float128_struct(tc, ret, expr->span, "this call returns one")) return out;
            for (int i = 0; i < param_count; i++) {
                if (!reject_float128_struct(tc, fn->func.params[i], expr->call.args[i]->span, "this argument")) return out;
            }
            if (ret->kind == HIR_TY_STRUCT) {
                if (is_incomplete(ret)) {
                    report_incomplete(tc, ret, expr->span, "the return type needs to be complete");
                    return out;
                }
                ret = completed_type(tc, ret);
            }

            HirExpr **args = NULL;
            if (expr->call.arg_count > 0) {
                args = ARENA_ARRAY(tc->arena, HirExpr *, (size_t)expr->call.arg_count);
                for (int i = 0; i < expr->call.arg_count; i++) {
                    args[i] = check_expr(tc, expr->call.args[i]);
                    if (i >= param_count) {
                        args[i] = promote_bits(tc, args[i]);
                        // Default argument promotions for `...`: float -> double, and the
                        // integer promotions (`char`, `short` -> `int`)
                        HirType *aty = args[i]->type;
                        if (aty->kind == HIR_TY_STRUCT || aty->kind == HIR_TY_VOID) {
                            char tbuf[128], msg[256];
                            format_type_name(aty, tbuf, sizeof(tbuf));
                            snprintf(msg, sizeof(msg),
                                     "cannot pass a value of type `%s` through `...`", tbuf);
                            diag_emit(tc->diag, DIAG_ERROR, expr->call.args[i]->span, msg,
                                      "variadic arguments must be scalars or pointers");
                        } else if (aty->kind == HIR_TY_FLOAT) {
                            args[i] = coerce_numeric(tc, args[i], tc->ty_double);
                        } else if (is_integer_type(aty)) {
                            args[i] = coerce_numeric(tc, args[i], promote(tc, aty));
                        }
                        continue;
                    }
                    if (tc->in_dead_code && is_numeric_type(args[i]->type) &&
                        is_declaration_only(fn->func.params[i])) continue;   // Never passed
                    if (!reject_long_double(tc, fn->func.params[i], expr->call.args[i]->span,
                                            "this parameter has type `%s`")) {
                        continue;
                    }
                    HirType *param = fn->func.params[i];
                    if (param->kind == HIR_TY_STRUCT && param->struct_def->is_transparent &&
                        !types_equal(param, args[i]->type)) {
                        HirExpr *v = transparent_arg(tc, param, expr->call.args[i], args[i]);
                        if (v) args[i] = v;
                        continue;
                    }
                    if (!is_assignable(fn->func.params[i], expr->call.args[i], args[i]->type)) {
                        char ebuf[128], fbuf[128], msg[320];
                        format_type_name(fn->func.params[i], ebuf, sizeof(ebuf));
                        format_type_name(args[i]->type, fbuf, sizeof(fbuf));
                        snprintf(msg, sizeof(msg),
                                 "mismatched argument type: expected `%s`, found `%s`", ebuf, fbuf);
                        diag_emit(tc->diag, DIAG_ERROR, expr->call.args[i]->span, msg, "wrong argument type");
                    } else {
                        args[i] = coerce_value(tc, args[i], fn->func.params[i], expr->call.args[i]->span);
                    }
                }
            }

            out->kind = HIR_EXPR_CALL;
            out->type = ret;
            if (callee->kind == HIR_EXPR_FUNC) {   // `f(x)`, and `(*f)(x)`
                out->call.func_name = callee->var.name;
                out->call.link_name = callee->var.link_name;
                const Symbol *sym = lookup_symbol(tc, callee->var.name);
                out->call.is_noreturn = sym && sym->kind == SYM_FUNC && sym->func_def->is_noreturn;
            } else {
                out->call.callee = callee;
                out->call.func_name = intern_cstr(tc->interner, "");
            }
            out->call.args = args;
            out->call.arg_count = expr->call.arg_count;
            out->call.fixed_arg_count = param_count;
            out->call.has_varargs = fn->func.is_variadic;
            return out;
        }

        case EXPR_VA_ARG: {
            HirExpr *ap = check_expr(tc, expr->va_arg.ap);
            HirType *ty = resolve_ast_type(tc, expr->va_arg.type, expr->span);
            if (ap->type->kind == HIR_TY_ERROR || ty->kind == HIR_TY_ERROR) return out;
            if (!is_va_list_type(tc, ap->type)) {
                diag_emit(tc->diag, DIAG_ERROR, expr->va_arg.ap->span,
                          "first operand of `va_arg` must be a `va_list`", "expected `va_list`");
                return out;
            }
            if (ty->kind == HIR_TY_BOOL || ty->kind == HIR_TY_CHAR || ty->kind == HIR_TY_SHORT ||
                ty->kind == HIR_TY_FLOAT) {
                char tbuf[128], msg[256];
                format_type_name(ty, tbuf, sizeof(tbuf));
                const char *promoted = ty->kind == HIR_TY_FLOAT ? "double" : "int";
                snprintf(msg, sizeof(msg),
                         "`%s` is promoted to `%s` when passed through `...`; use `va_arg(ap, %s)`",
                         tbuf, promoted, promoted);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "invalid `va_arg` type");
                return out;
            }
            if (!is_integer_type(ty) && ty->kind != HIR_TY_DOUBLE && !is_long_double(ty) && ty->kind != HIR_TY_POINTER) {
                char tbuf[128], msg[256];
                format_type_name(ty, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg), "`va_arg` of type `%s` is not supported", tbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg,
                          "expected an integer type, `double`, `long double`, or a pointer type");
                return out;
            }
            out->kind = HIR_EXPR_VA_ARG;
            out->type = ty;
            out->unary.operand = ap;
            return out;
        }

        case EXPR_CAST: {
            HirType *target = resolve_ast_type(tc, expr->cast.type, expr->span);
            HirExpr *operand = check_expr(tc, expr->cast.operand);
            if (target->kind == HIR_TY_ERROR || operand->type->kind == HIR_TY_ERROR) return out;
            HirType *from = operand->type;

            char tbuf[128], fbuf[128], msg[320];
            format_type_name(target, tbuf, sizeof(tbuf));
            format_type_name(from, fbuf, sizeof(fbuf));

            // `(void)expr`: evaluate and discard
            if (target->kind == HIR_TY_VOID) {
                out->kind = HIR_EXPR_CAST;
                out->type = target;
                out->unary.operand = operand;
                return out;
            }

            if (is_arith_type(target) && is_arith_type(from)) {
                HirExpr *conv = coerce_numeric(tc, operand, target);
                if (conv == operand) {
                    // Same type: still a new rvalue, not the operand itself (`(int)x = 1` is invalid)
                    out->kind = HIR_EXPR_CAST;
                    out->type = target;
                    out->unary.operand = operand;
                    return out;
                }
                return conv;
            }

            if (target->kind == HIR_TY_BOOL && is_address_type(from)) {
                return coerce_value(tc, operand, target, expr->span);
            }

            if (target->kind == HIR_TY_POINTER) {
                if (is_integer_type(from)) {
                    // Constants such as `(void *)-1` or <signal.h>'s `((void (*)(int))1)`
                    ConstVal v;
                    const char *why = NULL;
                    if (eval_const(operand, &v, &why) && !v.is_float) {
                        out->kind = HIR_EXPR_INT_LIT;
                        out->type = target;
                        out->int_val = v.i;
                        return out;
                    }
                }
                if (from->kind == HIR_TY_POINTER || from->kind == HIR_TY_ARRAY) {
                    // Lowered to MIR as a copy (ownership moves with it), or as a shared borrow
                    // when it only adds `const`. A cast that drops `const` is trusted, but the
                    // result still borrows what the `const` pointer did.
                    out->kind = HIR_EXPR_CAST;
                    out->type = target;
                    out->unary.operand = operand;
                    return out;
                }
                if (is_integer_type(from)) {
                    // Trusted, like a pointer from a function in another file
                    out->kind = HIR_EXPR_CAST;
                    out->type = target;
                    out->unary.operand = coerce_numeric(tc, operand, tc->ty_long);
                    return out;
                }
            }

            if (is_integer_type(target) && (from->kind == HIR_TY_POINTER || from->kind == HIR_TY_ARRAY)) {
                if (target->size < 8) {
                    snprintf(msg, sizeof(msg), "cannot cast `%s` to `%s`", fbuf, tbuf);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg,
                              "this loses half of the address: use `uintptr_t` or `long`");
                    return out;
                }
                InternedStr symbol;
                long long address;
                if (eval_address(operand, &symbol, &address) && !symbol) {
                    // The classic `(size_t)&((struct S *)0)->member`
                    out->kind = HIR_EXPR_INT_LIT;
                    out->type = target;
                    out->int_val = address;
                    return out;
                }
                out->kind = HIR_EXPR_CAST;   // The address: the pointer is only read
                out->type = target;
                out->unary.operand = operand;
                return out;
            }

            snprintf(msg, sizeof(msg), "cannot cast `%s` to `%s`", fbuf, tbuf);
            diag_emit(tc->diag, DIAG_ERROR, expr->span, msg,
                      "casts convert between numeric types or between pointer types");
            return out;
        }

        case EXPR_SIZEOF: {
            // The operand is type-checked for its type, but never evaluated
            HirType *ty;
            const AstExpr *operand = expr->size_of.operand;
            bool is_alignof = expr->size_of.is_alignof;
            const char *what = is_alignof ? "alignment" : "size";
            if (expr->size_of.type) {
                ty = resolve_ast_type(tc, expr->size_of.type, expr->span);
            } else if (!is_alignof && literal_array_size(tc, operand) > 0) {
                out->kind = HIR_EXPR_INT_LIT;
                out->type = tc->ty_ulong;   // `size_t`
                out->int_val = (long long)literal_array_size(tc, operand);
                return out;
            } else {
                // A function does not decay here. As it is never evaluated, a `long double` or
                // vector in it is no value.
                tc->in_dead_code++;
                const HirExpr *sized = check_expr_kind(tc, operand);
                tc->in_dead_code--;
                ty = sized->type;
                if (sized->kind == HIR_EXPR_FIELD && sized->field.field->bit_width) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "cannot take the %s of bit-field `%s`", what, sized->field.field->name);
                    diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "its size is not a number of bytes");
                    return out;
                }
            }
            if (ty->kind == HIR_TY_ERROR) return out;
            if (ty->kind == HIR_TY_VOID || ty->size == 0) {
                char tbuf[128], msg[256];
                format_type_name(ty, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg), "cannot take the %s of `%s`", what, tbuf);
                diag_emit(tc->diag, DIAG_ERROR, expr->span, msg,
                          ty->kind == HIR_TY_VOID ? (is_alignof ? "`void` has no alignment" : "`void` has no size")
                          : ty->kind == HIR_TY_FUNC ? (is_alignof ? "a function has no alignment" : "a function has no size")
                          : "incomplete type");
                return out;
            }
            out->kind = HIR_EXPR_INT_LIT;
            out->type = tc->ty_ulong;   // `size_t`
            out->int_val = (long long)(is_alignof ? ty->align : ty->size);
            return out;
        }

        case EXPR_OFFSETOF: {
            // A constant: the byte offset of the designated member
            HirType *ty = resolve_ast_type(tc, expr->offset_of.type, expr->span);
            long long offset = 0;
            for (int i = 0; i < expr->offset_of.step_count && ty->kind != HIR_TY_ERROR; i++) {
                const AstDesignator *step = &expr->offset_of.steps[i];
                char tbuf[128], msg[256];
                format_type_name(ty, tbuf, sizeof(tbuf));
                if (step->field) {
                    if (ty->kind != HIR_TY_STRUCT) {
                        snprintf(msg, sizeof(msg), "`offsetof` needs a struct or union, not `%s`", tbuf);
                        diag_emit(tc->diag, DIAG_ERROR, step->span, msg, "no members");
                        return out;
                    }
                    if (!ty->struct_def->is_complete) {
                        report_incomplete(tc, ty, step->span, "its members are not known here");
                        return out;
                    }
                    const HirField *field = find_member(ty->struct_def, step->field);
                    if (!field) {
                        snprintf(msg, sizeof(msg), "no field `%s` on type `%s`", step->field, tbuf);
                        diag_emit(tc->diag, DIAG_ERROR, step->span, msg, "unknown field");
                        return out;
                    }
                    while (!field->name) {
                        offset += (long long)field->offset;
                        field = find_member(field->type->struct_def, step->field);
                    }
                    if (field->bit_width) {
                        snprintf(msg, sizeof(msg), "`offsetof` cannot be applied to bit-field `%s`", step->field);
                        diag_emit(tc->diag, DIAG_ERROR, step->span, msg, "a bit-field has no byte offset");
                        return out;
                    }
                    offset += (long long)field->offset;
                    ty = field->type;
                } else {
                    if (ty->kind != HIR_TY_ARRAY) {
                        snprintf(msg, sizeof(msg), "cannot index into `%s` in `offsetof`", tbuf);
                        diag_emit(tc->diag, DIAG_ERROR, step->index->span, msg, "not an array");
                        return out;
                    }
                    long long index;
                    if (!eval_int_constant(tc, step->index, "`offsetof` index", &index)) return out;
                    offset += index * (long long)ty->array.elem->size;
                    ty = ty->array.elem;
                }
            }
            if (ty->kind == HIR_TY_ERROR) return out;
            out->kind = HIR_EXPR_INT_LIT;
            out->type = tc->ty_ulong;   // `size_t`
            out->int_val = offset;
            return out;
        }

        case EXPR_COMPOUND:
            return check_compound(tc, expr, out);

        case EXPR_GENERIC:
            return check_generic(tc, expr, out);

        case EXPR_STMT:
            return check_stmt_expr(tc, expr, out);

        case EXPR_INIT_LIST:
            diag_emit(tc->diag, DIAG_ERROR, expr->span, "an initializer list is not a value",
                      "write its type before it: `(T){ ... }`");
            return out;

        case EXPR_INDEX: {
            HirExpr *arr = check_expr(tc, expr->index.array);
            HirExpr *idx = check_expr(tc, expr->index.index);
            if (is_integer_type(arr->type) &&
                (idx->type->kind == HIR_TY_POINTER || idx->type->kind == HIR_TY_ARRAY)) {   // `2[p]` is `p[2]`
                HirExpr *ptr = idx;
                idx = arr;
                arr = ptr;
            }
            if (arr->type->kind != HIR_TY_POINTER && arr->type->kind != HIR_TY_ARRAY) {
                diag_emit(tc->diag, DIAG_ERROR, expr->index.array->span,
                          "cannot index into non-pointer/non-array value", "expected pointer or array");
                return out;
            }
            if (is_wide_int(idx->type)) idx = coerce_numeric(tc, idx, tc->ty_long);   // As gcc: an address is 64 bits
            if (!is_integer_type(idx->type)) {
                diag_emit(tc->diag, DIAG_ERROR, expr->index.index->span,
                          "array index must be an integer", "expected integer index");
                return out;
            }

            // Decay `T[N]` array into `T*` pointer for `*(arr + idx)` lowering
            HirType *ptr_ty = (arr->type->kind == HIR_TY_ARRAY)
                                  ? make_pointer_type(tc->arena, arr->type->array.elem, false)
                                  : arr->type;
            if (is_incomplete(ptr_ty->pointee)) {
                report_incomplete(tc, ptr_ty->pointee, expr->span, "cannot index this pointer");
                return out;
            }

            HirExpr *add = ARENA_NEW(tc->arena, HirExpr);
            add->kind = HIR_EXPR_BINARY;
            add->span = expr->span;
            add->type = ptr_ty;
            add->binary.op = TOKEN_PLUS;
            add->binary.lhs = arr;
            add->binary.rhs = idx;

            out->kind = HIR_EXPR_DEREF;
            out->type = ptr_ty->pointee;
            out->is_lvalue = (ptr_ty->pointee->kind != HIR_TY_ARRAY);
            out->unary.op = TOKEN_STAR;
            out->unary.operand = add;
            return out;
        }
    }
    return out;
}

// ----------------------------------------------------------------------------
// Initializers: `T x = value;` and `T x = { ... };`
// ----------------------------------------------------------------------------

static bool is_char_array(const HirType *t) {
    return t->kind == HIR_TY_ARRAY && t->array.elem->kind == HIR_TY_CHAR;
}

static bool is_aggregate(const HirType *t) {
    return t->kind == HIR_TY_ARRAY || (t->kind == HIR_TY_STRUCT && !is_complex_type(t));
}

// `int x = { 5 };` means `int x = 5;`
static const AstExpr *unwrap_scalar_init(const HirType *ty, const AstExpr *init) {
    while (init && init->kind == EXPR_INIT_LIST && !is_aggregate(ty) &&
           init->init_list.count == 1 && init->init_list.items[0].step_count == 0) {
        init = init->init_list.items[0].value;
    }
    return init;
}

// The list of `(T){ ... }` if that initializes a global of type `ty`, else `init`. gcc
// allows this, although it is not a constant expression.
static const AstExpr *unwrap_compound(TypeChecker *tc, const HirType *ty, const AstExpr *init) {
    if (init->kind != EXPR_COMPOUND) return init;
    const AstType *from = init->compound.type;
    if (from->kind == TYPE_ARRAY && !from->array.length) return init;
    return types_equal(ty, resolve_ast_type(tc, from, init->span)) ? init->compound.init : init;
}

// Whether `init` sets a variable of type `ty` piece by piece, rather than with one value
static bool needs_init_list(const HirType *ty, const AstExpr *init) {
    return ty->kind == HIR_TY_ARRAY || init->kind == EXPR_INIT_LIST;
}

// Checks one initializer `ast` of a place of type `ty` and converts it. `value` is the
// checked `ast` if the caller has it already. `what` is "variable" or "global".
static HirExpr *check_init_value(TypeChecker *tc, HirType *ty, const AstExpr *ast, HirExpr *value, const char *what) {
    if (!value) value = check_expr(tc, ast);
    if (is_assignable(ty, ast, value->type)) return coerce_value(tc, value, ty, ast->span);
    char tbuf[128], ibuf[128], msg[320];
    format_type_name(ty, tbuf, sizeof(tbuf));
    format_type_name(value->type, ibuf, sizeof(ibuf));
    snprintf(msg, sizeof(msg), "mismatched types in %s initializer: expected `%s`, found `%s`", what, tbuf, ibuf);
    diag_emit(tc->diag, DIAG_ERROR, ast->span, msg, "incompatible initializer");
    HirExpr *bad = ARENA_NEW(tc->arena, HirExpr);
    *bad = *value;
    bad->type = tc->ty_error;
    return bad;
}

// The member of a union that its initializer list set last
typedef struct {
    size_t offset;
    const HirStructDef *def;
    int member;
} ActiveMember;

typedef struct {
    TypeChecker *tc;
    const char *what;        // "variable" or "global", for messages
    ArenaVec *items;         // HirInitItem, without overlaps
    size_t end;              // Where the furthest item ends
    const HirType *unsized;  // The array whose length the list sets, or NULL
    long long unsized_len;
    ArenaVec active;         // ActiveMember
    const AstExpr *peeked;   // An expression checked to see its type but not used yet
    HirExpr *peeked_value;
    bool ok;
} InitCtx;

static void init_error(InitCtx *ic, Span span, const char *msg, const char *label) {
    diag_emit(ic->tc->diag, DIAG_ERROR, span, msg, label);
    ic->ok = false;
}

static void add_init_bits(InitCtx *ic, size_t offset, const HirField *f, HirExpr *value) {
    ARENA_VEC_PUSH(ic->tc->arena, *ic->items, HirInitItem) = (HirInitItem){
        .offset = offset, .type = f->type, .value = value, .bit_width = f->bit_width, .bit_offset = f->bit_offset
    };
    size_t end = offset + (size_t)(f->bit_offset + f->bit_width + 7) / 8;
    if (end > ic->end) ic->end = end;
}

static void add_init_item(InitCtx *ic, size_t offset, HirType *ty, HirExpr *value) {
    ARENA_VEC_PUSH(ic->tc->arena, *ic->items, HirInitItem) = (HirInitItem){
        .offset = offset, .type = ty, .value = value
    };
    if (offset + ty->size > ic->end) ic->end = offset + ty->size;
}

// Drops what earlier initializers put in [lo, hi), which a later one replaces. As in gcc, a
// string keeps its other characters (`{ .s = "abc", .s[1] = 'x' }`), but a struct value of
// which any part is replaced is dropped altogether.
static void clear_init_bits(InitCtx *ic, size_t lo_bit, size_t hi_bit) {
    size_t lo = lo_bit / 8, hi = (hi_bit + 7) / 8;
    if (lo >= ic->end) return;   // The usual case: initializers come in order
    HirInitItem *items = ic->items->data;
    size_t n = ic->items->len, kept = 0;
    HirInitItem split = {0};
    for (size_t i = 0; i < n; i++) {
        size_t a = items[i].offset, b = a + items[i].type->size;
        size_t a_bit = a * 8 + (size_t)items[i].bit_offset;
        size_t b_bit = items[i].bit_width ? a_bit + (size_t)items[i].bit_width : b * 8;
        if (a_bit >= hi_bit || b_bit <= lo_bit) items[kept++] = items[i];
        else if (is_char_array(items[i].type) && (a < lo || b > hi)) split = items[i];
    }
    ic->items->len = kept;
    for (size_t i = 0; split.value && split.type && i < split.type->size && i < split.value->str_len; i++) {
        size_t at = split.offset + i;
        if (at >= lo && at < hi) continue;
        HirExpr *c = ARENA_NEW(ic->tc->arena, HirExpr);
        c->kind = HIR_EXPR_INT_LIT;
        c->type = split.type->array.elem;
        c->span = split.value->span;
        c->int_val = hir_int_normalize(c->type, (unsigned char)split.value->str_val[i]);
        add_init_item(ic, at, c->type, c);
    }
}

static void clear_init_range(InitCtx *ic, size_t lo, size_t hi) {
    clear_init_bits(ic, lo * 8, hi * 8);
}

static HirExpr *peek_init_value(InitCtx *ic, const AstExpr *ast) {
    if (ic->peeked != ast) {
        ic->peeked = ast;
        ic->peeked_value = check_expr(ic->tc, ast);
    }
    return ic->peeked_value;
}

static void init_scalar(InitCtx *ic, HirType *ty, size_t off, const AstExpr *ast) {
    if (!reject_long_double(ic->tc, ty, ast->span, "this initializes a `%s`")) {
        ic->ok = false;
        return;
    }
    HirExpr *v = check_init_value(ic->tc, ty, ast, peek_init_value(ic, ast), ic->what);
    add_init_item(ic, off, ty, v);
}

static void init_string(InitCtx *ic, HirType *ty, size_t off, const AstExpr *ast) {
    HirExpr *str = check_expr(ic->tc, ast);
    if (ty == ic->unsized) {
        ic->unsized_len = (long long)str->str_len + 1;
    } else if (str->str_len > (size_t)ty->array.length) {   // C allows leaving out just the NUL
        char msg[160];
        snprintf(msg, sizeof(msg), "this string has %zu characters, but the array has room for %d",
                 str->str_len, ty->array.length);
        init_error(ic, ast->span, msg, "string too long");
        return;
    }
    if (ty == ic->unsized) ty = make_array_type(ic->tc->arena, ty->array.elem, (int)ic->unsized_len);
    str->type = ty;
    add_init_item(ic, off, ty, str);
}

static void init_list_items(InitCtx *ic, HirType *ty, size_t off, const AstExpr *list, int *pos,
                            int used, bool braced);

// The string literal `init` is, bare or in braces of its own, else NULL
static const AstExpr *string_init(const AstExpr *init) {
    if (init->kind == EXPR_INIT_LIST && init->init_list.count == 1 && init->init_list.items[0].step_count == 0) {
        init = init->init_list.items[0].value;
    }
    return init->kind == EXPR_STRING_LIT ? init : NULL;
}

// Initializes the whole of the `ty` at `off` from `init`, which stands for all of it
static void init_object(InitCtx *ic, HirType *ty, size_t off, const AstExpr *init) {
    if (strcmp(ic->what, "variable") != 0) init = unwrap_compound(ic->tc, ty, init);
    const AstExpr *str = string_init(init);
    if (str && is_char_array(ty)) {
        init_string(ic, ty, off, str);
    } else if (init->kind == EXPR_INIT_LIST && is_aggregate(ty)) {
        int pos = 0;
        init_list_items(ic, ty, off, init, &pos, 0, true);
    } else if (init->kind == EXPR_INIT_LIST) {
        init = unwrap_scalar_init(ty, init);
        if (init->kind != EXPR_INIT_LIST) {
            init_scalar(ic, ty, off, init);
        } else if (init->init_list.count > 0) {
            char tbuf[128], msg[256];
            format_type_name(ty, tbuf, sizeof(tbuf));
            snprintf(msg, sizeof(msg), "`%s` takes a single value", tbuf);
            init_error(ic, init->span, msg, "too many initializers");
        }
    } else if (ty->kind == HIR_TY_ARRAY) {
        char tbuf[128], msg[256];
        if (peek_init_value(ic, init)->type->kind == HIR_TY_ERROR) {
            ic->ok = false;
            return;
        }
        format_type_name(ty, tbuf, sizeof(tbuf));
        if (ty == ic->unsized) snprintf(msg, sizeof(msg), "an array cannot be initialized from a single value");
        else snprintf(msg, sizeof(msg), "`%s` cannot be initialized from a single value", tbuf);
        init_error(ic, init->span, msg, is_char_array(ty) ? "expected a string or `{ ... }`" : "expected `{ ... }`");
    } else {
        init_scalar(ic, ty, off, init);
    }
}

static long long init_member_count(const InitCtx *ic, const HirType *ty) {
    if (ty == ic->unsized) return 0x7fffffff;
    return ty->kind == HIR_TY_ARRAY ? ty->array.length : ty->struct_def->field_count;
}

static void set_active_member(InitCtx *ic, const HirType *ty, size_t off, int member, bool keep_same) {
    ActiveMember *all = ic->active.data;
    ActiveMember *found = NULL;
    for (size_t i = ic->active.len; keep_same && !found && i-- > 0;) {
        if (all[i].offset == off && all[i].def == ty->struct_def) found = &all[i];
    }
    if (!found || found->member != member) clear_init_range(ic, off, off + ty->size);
    if (found) found->member = member;
    else ARENA_VEC_PUSH(ic->tc->arena, ic->active, ActiveMember) = (ActiveMember){ off, ty->struct_def, member };
}

// The member or element of `ty` that designator `step` names, or -1 after an error. If it
// belongs to an anonymous member, gives that one, and `*inside` is set.
static long long designated_member(InitCtx *ic, const HirType *ty, const AstDesignator *step, bool *inside) {
    char tbuf[128], msg[256];
    format_type_name(ty, tbuf, sizeof(tbuf));
    *inside = false;
    if (step->field) {
        const HirField *f = ty->kind == HIR_TY_STRUCT ? find_member(ty->struct_def, step->field) : NULL;
        if (f) {
            *inside = f->name == NULL;
            return f - ty->struct_def->fields;
        }
        snprintf(msg, sizeof(msg), "no field `%s` on type `%s`", step->field, tbuf);
        init_error(ic, step->span, msg, "unknown field");
        return -1;
    }
    long long index;
    if (ty->kind != HIR_TY_ARRAY) {
        snprintf(msg, sizeof(msg), "cannot index into `%s`", tbuf);
        init_error(ic, step->index->span, msg, "not an array");
    } else if (!eval_int_constant(ic->tc, step->index, "array index", &index)) {
        ic->ok = false;
    } else if (index < 0 || index >= init_member_count(ic, ty)) {
        if (ty == ic->unsized) snprintf(msg, sizeof(msg), "array index %lld is out of range", index);
        else snprintf(msg, sizeof(msg), "array index %lld is outside of `%s`", index, tbuf);
        init_error(ic, step->index->span, msg, "no such element");
    } else {
        return index;
    }
    return -1;
}

// Initializes the members of the struct, union or array `ty` at `off` from the items of
// `list` from `*pos` on, as C11 6.7.9 says: in order, unless a designator picks another
// place to go on from. With `braced`, `list` belongs to `ty`. Otherwise its braces were
// left out (`int m[2][2] = { 1, 2, 3, 4 }`), and it takes only as many items as it needs.
// The first `used` designators of the first item have led here already.
static void init_list_items(InitCtx *ic, HirType *ty, size_t off, const AstExpr *list, int *pos,
                            int used, bool braced) {
    bool is_array = ty->kind == HIR_TY_ARRAY, is_union = !is_array && ty->struct_def->is_union;
    long long count = init_member_count(ic, ty), next = 0;
    char tbuf[128], msg[256];
    for (bool first = true; *pos < list->init_list.count; first = false) {
        const AstInitItem *item = &list->init_list.items[*pos];
        if (!first) used = 0;
        bool designated = item->step_count > used, inside = false;
        if (designated) {
            if (!first && !braced) return;   // It is for an enclosing list
            next = designated_member(ic, ty, &item->steps[used], &inside);
            if (next < 0) {
                (*pos)++;
                return;
            }
            if (!inside) used++;
        } else if (!is_array) {
            // Unnamed bit-fields are only padding
            while (next < count && !ty->struct_def->fields[next].name &&
                   ty->struct_def->fields[next].type->kind != HIR_TY_STRUCT) next++;
        }
        if (next >= count) {
            if (!braced) return;
            format_type_name(ty, tbuf, sizeof(tbuf));
            snprintf(msg, sizeof(msg), "too many initializers for `%s`", tbuf);
            init_error(ic, item->value->span, msg, "nothing left to initialize");
            return;
        }

        const AstExpr *value = item->value;
        const HirField *field = NULL;   // The member, in a struct
        HirType *mty;
        size_t moff;
        if (is_array) {
            mty = ty->array.elem;
            moff = off + (size_t)next * mty->size;
        } else {
            field = &ty->struct_def->fields[next];
            mty = completed_type(ic->tc, field->type);
            moff = off + field->offset;
        }
        bool deeper = item->step_count > used;   // More designators, for a part of this member

        // `value` sets the member as a whole, or only its first part if its braces were left out
        bool whole = !is_aggregate(mty) || value->kind == EXPR_INIT_LIST ||
                     (value->kind == EXPR_STRING_LIT && is_char_array(mty));
        if (!deeper && !whole) {
            const HirType *vty = peek_init_value(ic, value)->type;
            whole = vty->kind == HIR_TY_ERROR || (mty->kind == HIR_TY_STRUCT && types_equal(mty, vty));
        }
        whole = whole && !deeper;
        if (is_union) set_active_member(ic, ty, off, (int)next, !whole);
        if (field && field->bit_width) {
            size_t bit = moff * 8 + (size_t)field->bit_offset;
            clear_init_bits(ic, bit, bit + (size_t)field->bit_width);
        } else if (whole) {
            clear_init_range(ic, moff, moff + mty->size);
        }

        if (deeper && !is_aggregate(mty)) {
            format_type_name(mty, tbuf, sizeof(tbuf));
            snprintf(msg, sizeof(msg), "`%s` has no members to initialize", tbuf);
            init_error(ic, item->steps[used].span, msg, "not a struct, union or array");
            (*pos)++;
        } else if (mty->kind == HIR_TY_ARRAY && mty->array.length == 0) {
            init_error(ic, value->span, "a flexible array member cannot be initialized",
                       "set its elements in memory allocated for the struct");
            (*pos)++;
        } else if (field && field->bit_width) {
            value = unwrap_scalar_init(mty, value);
            if (value->kind == EXPR_INIT_LIST) {
                format_type_name(mty, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg), "`%s` takes a single value", tbuf);
                init_error(ic, value->span, msg, "too many initializers");
            } else {
                HirExpr *v = check_init_value(ic->tc, mty, value, peek_init_value(ic, value), ic->what);
                add_init_bits(ic, moff, field, v);
            }
            (*pos)++;
        } else if (!whole) {
            int before = *pos;
            init_list_items(ic, mty, moff, list, pos, used, false);
            if (*pos == before) {
                format_type_name(mty, tbuf, sizeof(tbuf));
                snprintf(msg, sizeof(msg), "`%s` has no members to initialize", tbuf);
                init_error(ic, value->span, msg, "nothing to initialize");
                (*pos)++;
            }
        } else {
            init_object(ic, mty, moff, value);
            (*pos)++;
        }
        if (ty == ic->unsized && next + 1 > ic->unsized_len) ic->unsized_len = next + 1;
        next = is_union ? count : next + 1;
    }
}

// Checks the initializer list or string `init` of a variable of type `ty`, and
// lists what to store where. `is_unsized`: `ty` is the type of `T name[]`, and gets its
// length here.
static bool check_init_list(TypeChecker *tc, HirType *ty, bool is_unsized, const AstExpr *init, const char *what,
                            ArenaVec *items) {
    if (ty->kind == HIR_TY_ERROR) return false;
    InitCtx ic = { .tc = tc, .what = what, .items = items, .unsized = is_unsized ? ty : NULL, .ok = true };
    init_object(&ic, ty, 0, init);
    if (is_unsized) {
        if (ic.unsized_len == 0) {
            if (ic.ok) init_error(&ic, init->span, "array size must be greater than zero", "no elements to count");
            ic.unsized_len = 1;
        }
        ty->array.length = (int)ic.unsized_len;
        ty->size = (size_t)ic.unsized_len * ty->array.elem->size;
    }
    return ic.ok;
}

// ============================================================================
// 5. STATEMENT TYPE CHECKING & LOWERING
// ============================================================================

static void define_static_local(TypeChecker *tc, const AstStmt *stmt, HirType *ty, bool is_unsized);
static void fold_global_init(TypeChecker *tc, const AstExpr *init, bool is_unsized, HirGlobal *g);

// Makes `out` the declaration of a local of type `ty`, set from `init` unless that is NULL
static void check_local_init(TypeChecker *tc, HirStmt *out, HirType *ty, bool is_unsized, const AstExpr *init) {
    out->kind = HIR_STMT_LOCAL_DECL;
    out->local_decl.type = ty;
    if (!init) return;
    init = unwrap_scalar_init(ty, init);
    if (!needs_init_list(ty, init)) {
        out->local_decl.init = check_init_value(tc, ty, init, NULL, "variable");
        return;
    }
    ArenaVec items = {0};
    if (check_init_list(tc, ty, is_unsized, init, "variable", &items)) {
        out->local_decl.has_init_list = true;
        out->local_decl.items = items.data;
        out->local_decl.item_count = (int)items.len;
    }
}

// `(T){ ... }`: a variable without a name. Outside of functions it is a global.
static HirExpr *check_compound(TypeChecker *tc, const AstExpr *expr, HirExpr *out) {
    const AstType *ast_ty = expr->compound.type;
    const AstExpr *init = expr->compound.init;
    bool is_unsized = ast_ty->kind == TYPE_ARRAY && !ast_ty->array.length;
    HirType *ty = is_unsized ? resolve_unsized_array(tc, ast_ty, expr->span)
                             : completed_type(tc, resolve_ast_type(tc, ast_ty, expr->span));
    if (ty->kind == HIR_TY_ERROR || !reject_long_double(tc, ty, expr->span, "this has type `%s`")) return out;
    if (ty->kind == HIR_TY_VOID || ty->kind == HIR_TY_FUNC || is_incomplete(ty)) {
        char tbuf[128], msg[256];
        format_type_name(ty, tbuf, sizeof(tbuf));
        snprintf(msg, sizeof(msg), "a value of type `%s` cannot be written out", tbuf);
        diag_emit(tc->diag, DIAG_ERROR, expr->span, msg, "not a complete type");
        return out;
    }
    out->is_lvalue = true;
    if (!tc->current_func) {
        char symbol[32];
        snprintf(symbol, sizeof(symbol), ".compound.%d", tc->static_count++);
        HirGlobal def = {
            .name = intern_cstr(tc->interner, "(compound literal)"), .link_name = intern_cstr(tc->interner, symbol),
            .type = ty, .is_static = true, .span = expr->span
        };
        fold_global_init(tc, init, is_unsized, &def);
        ARENA_VEC_PUSH(tc->arena, tc->globals, HirGlobal) = def;
        out->kind = HIR_EXPR_VAR;
        out->type = ty;
        out->var.name = def.name;
        out->var.is_global = true;
        out->var.link_name = def.link_name;
        return out;
    }
    HirStmt *decl = ARENA_NEW(tc->arena, HirStmt);
    decl->span = expr->span;
    decl->local_decl.name = intern_cstr(tc->interner, "(compound literal)");
    decl->local_decl.local_id = tc->next_local_id++;
    check_local_init(tc, decl, ty, is_unsized, init);
    out->kind = HIR_EXPR_COMPOUND;
    out->type = ty;
    out->compound = decl;
    return out;
}

// The entry for `name` in the current function, made on its first use
static Label *find_label(TypeChecker *tc, InternedStr name, Span span) {
    Label *all = tc->labels.data;
    for (size_t i = 0; i < tc->labels.len; i++) {
        if (all[i].name == name) return &all[i];
    }
    ARENA_VEC_PUSH(tc->arena, tc->labels, Label) = (Label){ name, span, false, NULL };
    all = tc->labels.data;
    return &all[tc->labels.len - 1];
}

static HirFunction *declare_function(TypeChecker *tc, const AstDecl *d);
static Symbol *find_in_scope(Scope *s, InternedStr name);
static void report_conflicting_types(TypeChecker *tc, InternedStr name, const HirType *was,
                                     const HirType *now, Span span);
static bool types_equal_unsized(const HirType *a, const HirType *b);

// The typedef named `name` that the current block declares, if any
static const TypedefEntry *typedef_in_current_scope(TypeChecker *tc, InternedStr name) {
    const TypedefEntry *typedefs = tc->typedefs.data;
    for (size_t i = tc->current_scope->typedef_mark; i < tc->typedefs.len; i++) {
        if (typedefs[i].alias == name) return &typedefs[i];
    }
    return NULL;
}

// `typedef struct Node Node;` in a block: the name means that type until the block ends
static void declare_local_typedef(TypeChecker *tc, const AstStmt *stmt) {
    InternedStr name = stmt->var_decl.name;
    HirType *target = resolve_typedef(tc, stmt->var_decl.type, stmt->var_decl.attrs, false, stmt->span);
    const TypedefEntry *earlier = typedef_in_current_scope(tc, name);
    if (earlier) {   // C11 allows repeating it with the same type
        if (!types_equal(earlier->target, target)) {
            char msg[160];
            snprintf(msg, sizeof(msg), "typedef `%s` is redefined with a different type", name);
            diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "conflicts with an earlier typedef");
        }
        return;
    }
    if (lookup_in_current_scope(tc, name)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "redefinition of `%s` in the same scope", name);
        diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "redefined here");
        return;
    }
    // The type is kept as resolved here, so that names in it (tags, `typeof(x)`) mean what
    // they meant here. Only a struct still incomplete is resolved again on each use, to
    // see it once it is defined.
    bool incomplete = is_incomplete(target);
    ARENA_VEC_PUSH(tc->arena, tc->typedefs, TypedefEntry) = (TypedefEntry){
        name, target, incomplete ? stmt->var_decl.type : NULL, stmt->var_decl.attrs, incomplete, stmt->span
    };
}

// Whether `ast` names a function type, as in `int f(int);` or `handler_fn on_exit;`
static bool is_function_type(TypeChecker *tc, const AstType *ast, Span span) {
    if (ast->kind == TYPE_FUNCTION) return true;
    if (ast->kind != TYPE_TYPEDEF_NAME && ast->kind != TYPE_TYPEOF) return false;
    return resolve_ast_type(tc, ast, span)->kind == HIR_TY_FUNC;
}

// `extern int count;` or `int f(int);` in a block: a name, in this block, for a global
// variable or a function, which may be defined elsewhere
static void declare_in_block(TypeChecker *tc, const AstStmt *stmt, bool is_unsized) {
    InternedStr name = stmt->var_decl.name;
    const AstType *ast = stmt->var_decl.type;
    HirType *ty = is_unsized ? resolve_unsized_array(tc, ast, stmt->span) : resolve_ast_type(tc, ast, stmt->span);
    if (ty->kind == HIR_TY_ERROR) return;
    if (stmt->var_decl.init) {   // Still declared, so that its uses are not errors too
        diag_emit(tc->diag, DIAG_ERROR, stmt->span, "an `extern` declaration in a block cannot have an initializer",
                  "define the variable at file scope");
    }
    if (stmt->var_decl.is_static) {
        diag_emit(tc->diag, DIAG_ERROR, stmt->span, "a function declared in a block cannot be `static`",
                  "declare it at file scope");
        return;
    }
    if (lookup_in_current_scope(tc, name)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "redefinition of `%s` in the same scope", name);
        diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "redefined here");
        return;
    }
    bool is_func = ty->kind == HIR_TY_FUNC;
    Scope *file = tc->current_scope;
    while (file->parent) file = file->parent;
    Symbol *outer = find_in_scope(file, name);
    if (outer && outer->kind == (is_func ? SYM_FUNC : SYM_VAR)) {
        if (!is_func && outer->is_thread_local != stmt->var_decl.is_thread_local) {
            char msg[160];
            snprintf(msg, sizeof(msg), "`%s` was declared %sthread-local, and is %s here", name,
                     outer->is_thread_local ? "" : "not ", stmt->var_decl.is_thread_local ? "thread-local" : "not");
            diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "declare it the same way each time");
            return;
        }
        if (!types_equal(outer->type, ty) && (is_func || !types_equal_unsized(outer->type, ty))) {
            report_conflicting_types(tc, name, outer->type, ty, stmt->span);
            return;
        }
        Symbol same = *outer;
        same.span = stmt->span;
        insert_symbol(tc, same);
        return;
    }
    if (outer) {
        char msg[160];
        snprintf(msg, sizeof(msg), "`%s` is declared at file scope as something else", name);
        diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "conflicting declaration");
        return;
    }
    if (is_func) {   // Like a file-scope declaration, but it goes in this scope
        AstDecl *d = ARENA_NEW(tc->arena, AstDecl);
        d->name = name;
        d->span = stmt->span;
        d->storage = STORAGE_EXTERN;
        if (ast->kind == TYPE_FUNCTION) {
            d->kind = DECL_FUNCTION;
            d->func.type = (AstType *)ast;
        } else {
            d->kind = DECL_VAR;
            d->var.type = (AstType *)ast;
        }
        declare_function(tc, d);
        return;
    }
    insert_symbol(tc, (Symbol){
        .name = name, .kind = SYM_VAR, .type = ty, .is_global = true, .link_name = name, .span = stmt->span,
        .is_thread_local = stmt->var_decl.is_thread_local
    });
}

// The x86-64 registers by number, in each size, for clobbers
static const char *const ASM_REG_NAMES[4][16] = {
    { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" },
    { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d" },
    { "ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8w", "r9w", "r10w", "r11w", "r12w", "r13w", "r14w", "r15w" },
    { "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil", "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b" },
};

#define ASM_MAX_REGS 12   // Registers operands may take: all but %rsp, %rbp, and two for the outputs' addresses

// Reads constraint `c` of operand `op` into `out`. `value` is the checked operand: an input's
// value, or an output's address.
static bool asm_constraint(TypeChecker *tc, const AstAsmOperand *op, const HirExpr *value, bool is_output,
                           int output_count, HirAsmOperand *out) {
    const char *c = op->constraint->str_val;
    size_t len = op->constraint->str_len;
    bool reg = false, mem = false, imm = false;
    int fixed = -1, match = -1;
    const char *bad = NULL;
    if (is_output && (len == 0 || (c[0] != '=' && c[0] != '+'))) bad = "an output's constraint starts with `=` or `+`";
    for (size_t i = 0; i < len && !bad && c[i] != ','; i++) {   // The first alternative
        switch (c[i]) {
            case '=': case '&': case '%': case '*': case '?': case '!': break;
            case '+': out->is_readwrite = true; break;
            case 'r': case 'q': case 'Q': case 'R': case 'l': reg = true; break;
            case 'g': reg = imm = true; break;
            case 'a': fixed = 0; break;
            case 'b': fixed = 3; break;
            case 'c': fixed = 1; break;
            case 'd': fixed = 2; break;
            case 'S': fixed = 6; break;
            case 'D': fixed = 7; break;
            case 'm': case 'o': case 'V': case '<': case '>': mem = true; break;
            case 'i': case 'n': case 'I': case 'J': case 'K': case 'L': case 'M': case 'N': case 'e': case 'Z': case 'E':
            case 'F': imm = true; break;
            default:
                if (c[i] >= '0' && c[i] <= '9' && !is_output) {
                    match = c[i] - '0';
                    if (match >= output_count) bad = "it names an operand that is not an output";
                } else {
                    bad = "this kind of operand is not supported (registers, `m`, `i` and digits are)";
                }
        }
    }
    if (bad) goto fail;
    if (is_output && !value->type->pointee) return false;   // Reported
    const HirType *ty = is_output ? value->type->pointee : value->type;
    ConstVal v;
    const char *why;
    if (!is_output && imm && is_integer_type(ty) && eval_const(value, &v, &why)) {
        out->kind = ASM_IMM;
        out->imm = v.i;
        return true;
    }
    if (match >= 0 || fixed >= 0 || reg) {
        out->kind = ASM_REG;
        out->fixed_reg = fixed;
        out->match = match;
        if (!(is_integer_type(ty) || ty->kind == HIR_TY_POINTER) || ty->size > 8) {
            bad = "a register holds an integer or a pointer";
            goto fail;
        }
        out->size = (int)ty->size;
        return true;
    }
    if (mem) {
        out->kind = ASM_MEM;
        out->size = (int)ty->size;
        return true;
    }
    if (imm) {
        diag_emit(tc->diag, DIAG_ERROR, op->expr->span, "the `__asm__` operand must be a constant",
                  "its constraint takes only a constant");
        return false;
    }
    bad = "it names no register, memory or constant";
fail: {
        char msg[160];
        snprintf(msg, sizeof(msg), "unsupported constraint \"%.*s\" in `__asm__`", (int)(len < 40 ? len : 40), c);
        diag_emit(tc->diag, DIAG_ERROR, op->constraint->span, msg, bad);
        return false;
    }
}

// Checks the `%0`, `%b[name]`, `%%` in `__asm__` text against its operands
static bool asm_check_text(TypeChecker *tc, const AstStmt *stmt, const HirAsm *a) {
    const char *t = a->tmpl;
    const char *bad = NULL;
    for (size_t i = 0; i < a->tmpl_len && !bad; i++) {
        if (t[i] != '%') continue;
        if (++i >= a->tmpl_len) { bad = "the text ends with `%`"; break; }
        char mod = 0;
        if (strchr("%={|}", t[i])) continue;
        if (strchr("bhwkqcPn", t[i]) && i + 1 < a->tmpl_len && (t[i + 1] == '[' || isdigit((unsigned char)t[i + 1]))) mod = t[i++];
        int n = -1;
        if (t[i] == '[') {
            size_t end = i + 1;
            while (end < a->tmpl_len && t[end] != ']') end++;
            for (int k = 0; k < a->operand_count; k++) {
                const char *name = a->operands[k].name;
                if (name && strlen(name) == end - i - 1 && memcmp(name, t + i + 1, end - i - 1) == 0) n = k;
            }
            if (n < 0) bad = "it names no operand";
            i = end;
        } else if (isdigit((unsigned char)t[i])) {
            n = 0;
            while (i < a->tmpl_len && isdigit((unsigned char)t[i])) n = n * 10 + (t[i++] - '0');
            i--;
            if (n >= a->operand_count) bad = "there is no operand with that number";
        } else {
            bad = t[i] == 'l' ? "labels (`asm goto`) are not supported" : "this operand modifier is not supported";
        }
        if (bad || n < 0) break;
        const HirAsmOperand *op = &a->operands[n];
        if ((mod == 'c' || mod == 'P' || mod == 'n') && op->kind != ASM_IMM) bad = "`%c`, `%P` and `%n` need a constant operand";
        if (mod == 'h' && !(op->kind == ASM_REG && op->fixed_reg >= 0 && op->fixed_reg <= 3)) {
            bad = "`%h` needs an operand in `a`, `b`, `c` or `d`";
        }
    }
    if (!bad) return true;
    char msg[160];
    snprintf(msg, sizeof(msg), "cannot use this `%%` in `__asm__` text: %s", bad);
    diag_emit(tc->diag, DIAG_ERROR, stmt->asm_stmt.tmpl->span, msg, "in this text");
    return false;
}

// `__asm__("..." : outputs : inputs : clobbers)`: a call to `__asm__`, see HirAsm
static HirExpr *check_asm(TypeChecker *tc, const AstStmt *stmt) {
    HirExpr *out = ARENA_NEW(tc->arena, HirExpr);
    out->kind = HIR_EXPR_INT_LIT;   // Stands in after an error
    out->type = tc->ty_int;
    out->span = stmt->span;
    int n = stmt->asm_stmt.operand_count;
    HirAsm *a = ARENA_NEW(tc->arena, HirAsm);
    a->tmpl = stmt->asm_stmt.tmpl->str_val;
    a->tmpl_len = stmt->asm_stmt.tmpl->str_len;
    a->is_basic = stmt->asm_stmt.is_basic;
    a->operand_count = n;
    a->operands = ARENA_ARRAY(tc->arena, HirAsmOperand, (size_t)(n > 0 ? n : 1));
    HirExpr **args = ARENA_ARRAY(tc->arena, HirExpr *, (size_t)(n > 0 ? n : 1));
    bool ok = true;
    int regs = 0;
    for (int i = 0; i < n; i++) {
        const AstAsmOperand *op = &stmt->asm_stmt.operands[i];
        bool is_output = i < stmt->asm_stmt.output_count;
        HirAsmOperand *h = &a->operands[i];
        h->name = op->name;
        h->is_output = is_output;
        h->fixed_reg = h->match = -1;
        // The constraint says whether an input goes by value or by address, so look at it first
        const char *c = op->constraint->str_val;
        bool by_address = is_output || (memchr(c, 'm', op->constraint->str_len) && !strpbrk(c, "rgqabcdSD0123456789"));
        HirExpr *value;
        if (by_address) {
            AstExpr *addr = ARENA_NEW(tc->arena, AstExpr);
            addr->kind = EXPR_UNARY;
            addr->span = op->expr->span;
            addr->unary.op = TOKEN_AMPERSAND;
            addr->unary.operand = op->expr;
            addr->depth = op->expr->depth + 1;
            value = check_expr(tc, addr);
        } else {
            value = check_expr(tc, op->expr);
        }
        args[i] = value;
        if (value->type->kind == HIR_TY_ERROR) { ok = false; continue; }
        if (is_output && value->type->pointee && value->type->pointee->is_const) {
            diag_emit(tc->diag, DIAG_ERROR, op->expr->span, "an `__asm__` output cannot be `const`", "it is written");
            ok = false;
            continue;
        }
        if (!asm_constraint(tc, op, value, is_output, stmt->asm_stmt.output_count, h)) { ok = false; continue; }
        if (h->kind != ASM_IMM && h->match < 0) regs++;
    }
    for (int i = 0; i < stmt->asm_stmt.clobber_count; i++) {
        const AstExpr *c = stmt->asm_stmt.clobbers[i];
        const char *name = c->str_val;
        if (name[0] == '%') name++;
        if (!strcmp(name, "memory") || !strcmp(name, "cc") || !strncmp(name, "xmm", 3) || !strncmp(name, "st", 2) ||
            !strncmp(name, "ymm", 3) || !strcmp(name, "dirflag") || !strcmp(name, "fpsr") || !strcmp(name, "flags")) continue;
        int found = -1;
        for (int s = 0; s < 4; s++) {
            for (int r = 0; r < 16; r++) if (!strcmp(name, ASM_REG_NAMES[s][r])) found = r;
        }
        if (found == 4 || found == 5) {
            diag_emit(tc->diag, DIAG_ERROR, c->span, "`__asm__` cannot change %rsp or %rbp", "the frame needs them");
            ok = false;
        } else if (found < 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "unknown register `%s` in `__asm__` clobbers", name);
            diag_emit(tc->diag, DIAG_ERROR, c->span, msg, "not an x86-64 register");
            ok = false;
        } else {
            a->clobbers |= 1u << found;
        }
    }
    if (!ok) return out;
    // Two inputs, or two outputs, cannot be in the same named register, nor in a clobbered one.
    // An input and an output can: the input goes in before, the output comes out after.
    for (int i = 0; i < n; i++) {
        const HirAsmOperand *h = &a->operands[i];
        if (h->kind != ASM_REG || h->fixed_reg < 0) continue;
        bool taken = a->clobbers >> h->fixed_reg & 1;
        for (int k = 0; k < i && !taken; k++) {
            const HirAsmOperand *o = &a->operands[k];
            taken = o->kind == ASM_REG && o->fixed_reg == h->fixed_reg && o->is_output == h->is_output;
        }
        if (taken) {
            diag_emit(tc->diag, DIAG_ERROR, stmt->asm_stmt.operands[i].span,
                      "this `__asm__` operand's register is already used by another operand or a clobber",
                      "two values cannot share it");
            return out;
        }
    }
    for (int r = 0; r < 16; r++) regs += a->clobbers >> r & 1;
    if (regs > ASM_MAX_REGS) {
        diag_emit(tc->diag, DIAG_ERROR, stmt->span, "this `__asm__` needs more registers than there are",
                  "fewer register operands or clobbers");
        return out;
    }
    if (!a->is_basic && !asm_check_text(tc, stmt, a)) return out;
    InternedStr name = intern_cstr(tc->interner, "__asm__");
    out->kind = HIR_EXPR_CALL;
    out->type = tc->ty_void;
    out->call.func_name = name;
    out->call.link_name = name;
    out->call.args = args;
    out->call.arg_count = n;
    out->call.fixed_arg_count = n;
    out->call.asm_info = a;
    return out;
}

// In a `switch` before its first label, the first statement that would have to run: one
// that is not a declaration, or a declaration of a local that sets its value. NULL if none.
static const AstStmt *unreachable_work(const AstStmt *st) {
    if (st->kind == STMT_TAGS) return NULL;
    if (st->kind == STMT_VAR_DECL) {
        const bool sets = st->var_decl.init && !st->var_decl.is_static && !st->var_decl.is_extern &&
                          !st->var_decl.is_typedef;
        return sets ? st : NULL;
    }
    if (st->kind == STMT_BLOCK && (st->block.is_decl_group || st->block.stmt_count == 0)) {
        for (int i = 0; i < st->block.stmt_count; i++) {
            const AstStmt *found = unreachable_work(st->block.stmts[i]);
            if (found) return found;
        }
        return NULL;
    }
    return st;
}

static HirStmt *check_stmt(TypeChecker *tc, const AstStmt *stmt) {
    HirStmt *out = ARENA_NEW(tc->arena, HirStmt);
    out->span = stmt->span;

    switch (stmt->kind) {
        case STMT_BLOCK: {
            bool scoped = !stmt->block.is_decl_group;
            if (scoped) push_scope(tc);
            out->kind = HIR_STMT_BLOCK;
            out->block.is_decl_group = !scoped;
            out->block.stmt_count = stmt->block.stmt_count;
            if (stmt->block.stmt_count > 0) {
                out->block.stmts = ARENA_ARRAY(tc->arena, HirStmt *, (size_t)stmt->block.stmt_count);
                for (int i = 0; i < stmt->block.stmt_count; i++) {
                    out->block.stmts[i] = check_stmt(tc, stmt->block.stmts[i]);
                }
            }
            if (scoped) pop_scope(tc);
            return out;
        }

        case STMT_VAR_DECL: {
            const AstType *ast_ty = stmt->var_decl.type;
            bool is_unsized = (stmt->var_decl.init || stmt->var_decl.is_extern) && ast_ty->kind == TYPE_ARRAY &&
                              !ast_ty->array.length;
            if (stmt->var_decl.is_typedef) {
                declare_local_typedef(tc, stmt);
                out->kind = HIR_STMT_BLOCK;   // Nothing to run
                out->block.is_decl_group = true;
                return out;
            }
            if (typedef_in_current_scope(tc, stmt->var_decl.name)) {
                char msg[128];
                snprintf(msg, sizeof(msg), "`%s` is already a typedef in this block", stmt->var_decl.name);
                diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "redeclared as something else");
            }
            if (stmt->var_decl.is_extern || is_function_type(tc, ast_ty, stmt->span)) {
                declare_in_block(tc, stmt, is_unsized);
                out->kind = HIR_STMT_BLOCK;   // Nothing to run
                out->block.is_decl_group = true;
                return out;
            }
            HirType *var_ty = is_unsized ? resolve_unsized_array(tc, ast_ty, stmt->span)
                                         : resolve_ast_type(tc, ast_ty, stmt->span);
            var_ty = variable_type(tc, var_ty, stmt->var_decl.attrs);
            if (var_ty->kind == HIR_TY_VOID) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->span,
                          "variable declared with incomplete type `void`", "cannot have type `void`");
                var_ty = tc->ty_error;
            } else if (var_ty->kind == HIR_TY_FUNC) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->span,
                          "function declarations inside functions are not supported yet",
                          "declare it at file scope");
                var_ty = tc->ty_error;
            } else if (!reject_long_double(tc, var_ty, stmt->span, "a `%s` variable")) {
                var_ty = tc->ty_error;
            } else if (is_incomplete(var_ty)) {
                report_incomplete(tc, var_ty, stmt->span, "a variable needs a complete type");
                var_ty = tc->ty_error;
            }

            if (lookup_in_current_scope(tc, stmt->var_decl.name)) {
                char msg[128];
                snprintf(msg, sizeof(msg), "redefinition of `%s` in the same scope",
                         stmt->var_decl.name);
                diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "redefined here");
            }

            if (stmt->var_decl.is_static) {
                define_static_local(tc, stmt, var_ty, is_unsized);
                out->kind = HIR_STMT_BLOCK;   // Nothing to run: it is set before the program starts
                out->block.is_decl_group = true;
                return out;
            }

            // In scope in its own initializer, as in `T *p = malloc(sizeof(*p))`
            uint32_t id = tc->next_local_id++;
            insert_symbol(tc, (Symbol){
                .name = stmt->var_decl.name,
                .kind = SYM_VAR,
                .type = var_ty,
                .local_id = id,
                .span = stmt->span
            });

            out->local_decl.name = stmt->var_decl.name;
            out->local_decl.local_id = id;
            check_local_init(tc, out, var_ty, is_unsized, stmt->var_decl.init);
            return out;
        }

        case STMT_IF: {
            HirExpr *cond = truth_value(tc, check_expr(tc, stmt->if_stmt.cond));
            if (cond->type->kind == HIR_TY_STRUCT || cond->type->kind == HIR_TY_VOID) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->if_stmt.cond->span,
                          "`if` condition must be a scalar (integer, float, or pointer)",
                          "invalid condition type");
            }
            out->kind = HIR_STMT_IF;
            out->if_stmt.cond = cond;
            out->if_stmt.then_branch = check_stmt(tc, stmt->if_stmt.then_branch);
            out->if_stmt.else_branch = stmt->if_stmt.else_branch
                                           ? check_stmt(tc, stmt->if_stmt.else_branch)
                                           : NULL;
            return out;
        }

        case STMT_WHILE: {
            HirExpr *cond = truth_value(tc, check_expr(tc, stmt->while_stmt.cond));
            if (cond->type->kind == HIR_TY_STRUCT || cond->type->kind == HIR_TY_VOID) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->while_stmt.cond->span,
                          "`while` condition must be a scalar (integer, float, or pointer)",
                          "invalid condition type");
            }
            tc->loop_depth++;
            HirStmt *body = check_stmt(tc, stmt->while_stmt.body);
            tc->loop_depth--;

            out->kind = HIR_STMT_WHILE;
            out->while_stmt.cond = cond;
            out->while_stmt.body = body;
            out->while_stmt.is_do = stmt->while_stmt.is_do;
            return out;
        }

        case STMT_FOR: {
            push_scope(tc);

            HirStmt *init_hir = stmt->for_stmt.init ? check_stmt(tc, stmt->for_stmt.init) : NULL;
            const AstStmt *first = stmt->for_stmt.init;
            while (first && first->kind == STMT_BLOCK && first->block.stmt_count > 0) {
                first = first->block.stmts[first->block.stmt_count - 1];
            }
            if (first && first->kind == STMT_VAR_DECL && first->var_decl.is_static) {
                diag_emit(tc->diag, DIAG_ERROR, first->span, "a `for` loop cannot declare a `static` variable",
                          "declare it before the loop");
            }

            HirExpr *cond_hir = NULL;
            if (stmt->for_stmt.cond) {
                cond_hir = truth_value(tc, check_expr(tc, stmt->for_stmt.cond));
                if (cond_hir->type->kind == HIR_TY_STRUCT || cond_hir->type->kind == HIR_TY_VOID) {
                    diag_emit(tc->diag, DIAG_ERROR, stmt->for_stmt.cond->span,
                              "`for` condition must be a scalar", "invalid condition type");
                }
            } else {
                cond_hir = ARENA_NEW(tc->arena, HirExpr);
                cond_hir->kind = HIR_EXPR_INT_LIT;
                cond_hir->type = tc->ty_int;
                cond_hir->span = stmt->span;
                cond_hir->int_val = 1;
            }

            tc->loop_depth++;
            HirStmt *body_hir = check_stmt(tc, stmt->for_stmt.body);
            tc->loop_depth--;

            HirStmt *step_hir = NULL;
            if (stmt->for_stmt.step) {
                step_hir = ARENA_NEW(tc->arena, HirStmt);
                step_hir->kind = HIR_STMT_EXPR;
                step_hir->span = stmt->for_stmt.step->span;
                step_hir->expr_stmt.expr = check_discarded_expr(tc, stmt->for_stmt.step);
            }

            pop_scope(tc);

            HirStmt *loop_body = body_hir;
            if (step_hir) {
                loop_body = ARENA_NEW(tc->arena, HirStmt);
                loop_body->kind = HIR_STMT_BLOCK;
                loop_body->span = stmt->span;
                loop_body->block.stmt_count = 2;
                loop_body->block.stmts = ARENA_ARRAY(tc->arena, HirStmt *, 2);
                loop_body->block.stmts[0] = body_hir;
                loop_body->block.stmts[1] = step_hir;
            }

            HirStmt *while_hir = ARENA_NEW(tc->arena, HirStmt);
            while_hir->kind = HIR_STMT_WHILE;
            while_hir->span = stmt->span;
            while_hir->while_stmt.cond = cond_hir;
            while_hir->while_stmt.body = body_hir;
            while_hir->while_stmt.step = step_hir;

            out->kind = HIR_STMT_BLOCK;
            if (init_hir) {
                out->block.stmt_count = 2;
                out->block.stmts = ARENA_ARRAY(tc->arena, HirStmt *, 2);
                out->block.stmts[0] = init_hir;
                out->block.stmts[1] = while_hir;
            } else {
                out->block.stmt_count = 1;
                out->block.stmts = ARENA_ARRAY(tc->arena, HirStmt *, 1);
                out->block.stmts[0] = while_hir;
            }
            return out;
        }

        case STMT_SWITCH: {
            HirExpr *cond = check_expr(tc, stmt->switch_stmt.cond);
            bool int_cond = is_integer_type(cond->type);
            if (is_wide_int(cond->type)) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->switch_stmt.cond->span,
                          "a `switch` on an `__int128` is not supported yet", "convert it to `long` first");
            } else if (!int_cond && cond->type->kind != HIR_TY_ERROR) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->switch_stmt.cond->span,
                          "`switch` condition must have an integer or `char` type",
                          "expected integer expression");
            }
            // The condition is promoted, and each `case` value converted to its type
            if (int_cond) cond = promote_bits(tc, cond);
            if (int_cond) cond = coerce_numeric(tc, cond, promote(tc, cond->type));

            push_scope(tc);
            tc->switch_depth++;

            int ccount = stmt->switch_stmt.case_count;
            HirSwitchCase *cases = NULL;
            if (ccount > 0) {
                cases = ARENA_ARRAY(tc->arena, HirSwitchCase, (size_t)ccount);
                for (int c = 0; c < ccount; c++) {
                    AstSwitchCase ac = stmt->switch_stmt.cases[c];
                    cases[c].is_default = ac.is_default;
                    cases[c].is_unlabeled = ac.is_unlabeled;
                    cases[c].span = ac.span;
                    long long val = 0;
                    bool valid = !ac.is_unlabeled &&
                                 (ac.is_default || eval_int_constant(tc, ac.value, "`case` value", &val));
                    cases[c].case_val = int_cond ? hir_int_normalize(cond->type, (unsigned long long)val) : val;
                    for (int k = 0; valid && int_cond && k < c; k++) {
                        if (cases[k].is_unlabeled || cases[k].is_default != ac.is_default ||
                            cases[k].case_val != cases[c].case_val) continue;
                        char msg[96];
                        if (ac.is_default) snprintf(msg, sizeof(msg), "multiple `default` labels in one `switch`");
                        else snprintf(msg, sizeof(msg), "duplicate `case` value %lld", cases[c].case_val);
                        diag_emit(tc->diag, DIAG_ERROR, ac.is_default ? ac.span : ac.value->span, msg,
                                  "already handled above");
                        break;
                    }
                    for (int s = 0; ac.is_unlabeled && s < ac.stmt_count; s++) {
                        const AstStmt *dead = unreachable_work(ac.stmts[s]);
                        if (!dead) continue;
                        diag_emit(tc->diag, DIAG_ERROR, dead->span,
                                  "this never runs: the `switch` jumps past it to a `case` or `default`",
                                  dead->kind == STMT_VAR_DECL ? "the variable is declared, but not set"
                                                              : "before the first label");
                        break;
                    }
                    cases[c].stmt_count = ac.stmt_count;
                    if (ac.stmt_count > 0) {
                        cases[c].stmts = ARENA_ARRAY(tc->arena, HirStmt *, (size_t)ac.stmt_count);
                        for (int s = 0; s < ac.stmt_count; s++) {
                            cases[c].stmts[s] = check_stmt(tc, ac.stmts[s]);
                        }
                    } else {
                        cases[c].stmts = NULL;
                    }
                }
            }

            tc->switch_depth--;
            pop_scope(tc);

            out->kind = HIR_STMT_SWITCH;
            out->switch_stmt.cond = cond;
            out->switch_stmt.cases = cases;
            out->switch_stmt.case_count = ccount;
            return out;
        }

        case STMT_BREAK:
            if (tc->loop_depth == 0 && tc->switch_depth == 0) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->span,
                          "cannot `break` outside of a loop or `switch` statement",
                          "`break` not inside loop or `switch`");
            }
            out->kind = HIR_STMT_BREAK;
            return out;

        case STMT_GOTO:
            out->kind = HIR_STMT_GOTO;
            out->jump.label = stmt->jump.label;
            if (stmt->jump.label) find_label(tc, stmt->jump.label, stmt->span);
            if (stmt->jump.target) {   // `goto *p;`
                HirType *ty;
                HirExpr *target = plain_value(tc, check_expr(tc, stmt->jump.target), &ty);
                if (ty->kind == HIR_TY_ERROR) return out;
                if (ty->kind != HIR_TY_POINTER) {
                    char tbuf[128], msg[200];
                    format_type_name(ty, tbuf, sizeof(tbuf));
                    snprintf(msg, sizeof(msg), "`goto *` needs a pointer, not `%s`", tbuf);
                    diag_emit(tc->diag, DIAG_ERROR, target->span, msg, "not a label's address");
                    return out;
                }
                out->jump.target = target;
                if (!tc->computed_goto_span.line) tc->computed_goto_span = stmt->span;
            }
            return out;

        case STMT_LABEL: {
            Label *label = find_label(tc, stmt->jump.label, stmt->span);
            if (label->is_defined) {
                char msg[160];
                snprintf(msg, sizeof(msg), "label `%s` is already defined in this function", stmt->jump.label);
                diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "redefined here");
            }
            label->is_defined = true;
            label->span = stmt->span;
            out->kind = HIR_STMT_LABEL;
            out->jump.label = stmt->jump.label;
            out->jump.body = stmt->jump.body ? check_stmt(tc, stmt->jump.body) : NULL;
            return out;
        }

        case STMT_CONTINUE:
            if (tc->loop_depth == 0) {
                diag_emit(tc->diag, DIAG_ERROR, stmt->span,
                          "cannot `continue` outside of a loop",
                          "`continue` not inside a loop");
            }
            out->kind = HIR_STMT_CONTINUE;
            return out;

        case STMT_RETURN: {
            HirType *expected = tc->current_func->return_type;
            HirExpr *val = NULL;

            if (stmt->return_stmt.value) {
                val = check_expr(tc, stmt->return_stmt.value);
                if (expected->kind == HIR_TY_VOID) {
                    diag_emit(tc->diag, DIAG_ERROR, stmt->return_stmt.value->span,
                              "`return` with a value in function returning `void`",
                              "unexpected return value");
                } else if (!is_assignable(expected, stmt->return_stmt.value, val->type)) {
                    char ebuf[128], fbuf[128], msg[320];
                    format_type_name(expected, ebuf, sizeof(ebuf));
                    format_type_name(val->type, fbuf, sizeof(fbuf));
                    snprintf(msg, sizeof(msg),
                             "mismatched return type: expected `%s`, found `%s`", ebuf, fbuf);
                    diag_emit(tc->diag, DIAG_ERROR, stmt->return_stmt.value->span, msg, "wrong return type");
                } else {
                    val = coerce_value(tc, val, expected, stmt->return_stmt.value->span);
                }
            } else if (expected->kind != HIR_TY_VOID && expected->kind != HIR_TY_ERROR) {
                char ebuf[128], msg[256];
                format_type_name(expected, ebuf, sizeof(ebuf));
                snprintf(msg, sizeof(msg), "non-void function must return a value of type `%s`", ebuf);
                diag_emit(tc->diag, DIAG_ERROR, stmt->span, msg, "missing return value");
            }

            out->kind = HIR_STMT_RETURN;
            out->return_stmt.value = val;
            return out;
        }

        case STMT_EXPR:
            out->kind = HIR_STMT_EXPR;
            out->expr_stmt.expr = check_discarded_expr(tc, stmt->expr_stmt.expr);
            return out;

        case STMT_ASM:
            out->kind = HIR_STMT_EXPR;
            out->expr_stmt.expr = check_asm(tc, stmt);
            return out;

        case STMT_TAGS:
            for (int i = 0; i < stmt->tags.decl_count; i++) define_tag(tc, stmt->tags.decls[i]);
            out->kind = HIR_STMT_BLOCK;   // Nothing to run
            out->block.is_decl_group = true;
            return out;
    }
    return out;
}

// ============================================================================
// 6. TOP-LEVEL TRANSLATION UNIT PASSES
// ============================================================================

// ----------------------------------------------------------------------------
// Global variables: constant initializers folded at compile time
// ----------------------------------------------------------------------------

// Wrap an integer result to the width and signedness of `ty`, as the generated code
// would. Done with unsigned arithmetic: no undefined behavior here.
static long long const_wrap(const HirType *ty, unsigned long long v) {
    return hir_is_integer(ty) ? hir_int_normalize(ty, v) : (long long)v;
}

// `ty` is the type the integer `v.i` has, which says how to read its bits
static double const_as_float(ConstVal v, const HirType *ty) {
    if (v.is_float) return v.f;
    if (ty && ty->kind == HIR_TY_LONG && ty->is_unsigned) return (double)(unsigned long long)v.i;
    return (double)v.i;
}

// Whether the floating value `f` converts to integer type `ty` without overflow
static bool float_fits_int(long double f, const HirType *ty) {
    if (f != f) return false;   // NaN
    int bits = (int)ty->size * 8;
    long double hi = (long double)(1ULL << (bits - 1)) * (ty->is_unsigned ? 2.0L : 1.0L);
    long double lo = ty->is_unsigned ? -1.0L : -hi - 1.0L;
    return f > lo && f < hi;
}

// Rounds the parts of complex value `v` to complex type `ty`'s
static ConstVal complex_const(const HirType *ty, double re, double im) {
    if (complex_elem(ty)->kind == HIR_TY_FLOAT) {
        re = (float)re;
        im = (float)im;
    }
    return (ConstVal){ .is_float = true, .is_complex = true, .f = re, .im = im };
}

// `v`, of type `ty`, as the parts of a complex number
static void complex_parts(ConstVal v, const HirType *ty, double *re, double *im) {
    *re = v.is_complex ? v.f : const_as_float(v, ty);
    *im = v.is_complex ? v.im : 0.0;
}

// Arithmetic on complex constants `a` and `b` (or real ones, in `lhs` and `rhs`'s types)
static bool eval_complex_binary(const HirExpr *e, ConstVal a, ConstVal b, ConstVal *out, const char **why) {
    double ar, ai, br, bi;
    complex_parts(a, e->binary.lhs->type, &ar, &ai);
    complex_parts(b, e->binary.rhs->type, &br, &bi);
    switch (e->binary.op) {
        case TOKEN_EQUAL_EQUAL: *out = (ConstVal){ .i = ar == br && ai == bi }; return true;
        case TOKEN_BANG_EQUAL:  *out = (ConstVal){ .i = ar != br || ai != bi }; return true;
        case TOKEN_PLUS:  *out = complex_const(e->type, ar + br, ai + bi); return true;
        case TOKEN_MINUS: *out = complex_const(e->type, ar - br, ai - bi); return true;
        case TOKEN_STAR:
            if (!b.is_complex) *out = complex_const(e->type, ar * br, ai * br);
            else if (!a.is_complex) *out = complex_const(e->type, ar * br, ar * bi);
            else *out = complex_const(e->type, ar * br - ai * bi, ar * bi + ai * br);
            return true;
        case TOKEN_SLASH: {
            if (!b.is_complex) {
                *out = complex_const(e->type, ar / br, ai / br);
                return true;
            }
            double d = br * br + bi * bi;
            if (d == 0.0 || d != d) {
                *why = "complex division by zero, or by a value that is not finite";
                return false;
            }
            *out = complex_const(e->type, (ar * br + ai * bi) / d, (ai * br - ar * bi) / d);
            return true;
        }
        default:
            *why = "unsupported operator in a constant";
            return false;
    }
}

// Evaluates a constant expression: literals, arithmetic and numeric casts. Returns
// false (with a reason) for anything that needs the program to run.
static bool eval_const(const HirExpr *e, ConstVal *out, const char **why) {
    switch (e->kind) {
        case HIR_EXPR_COMPLEX: {
            ConstVal re, im;
            if (!eval_const(e->binary.lhs, &re, why) || !eval_const(e->binary.rhs, &im, why)) return false;
            *out = complex_const(e->type, const_as_float(re, e->binary.lhs->type),
                                 const_as_float(im, e->binary.rhs->type));
            return true;
        }
        case HIR_EXPR_FIELD: {   // `__real__ z`
            ConstVal v;
            if (!is_complex_type(e->field.base->type)) break;
            if (!eval_const(e->field.base, &v, why)) return false;
            *out = (ConstVal){ .is_float = true, .f = e->field.field->offset ? v.im : v.f };
            return true;
        }
        case HIR_EXPR_INT_LIT:
            *out = (ConstVal){ .i = e->int_val };
            return true;
        case HIR_EXPR_FLOAT_LIT:
            if (is_long_double(e->type)) {
                *out = long_const(ld_value(e->ld_val));
                return true;
            }
            *out = (ConstVal){ .is_float = true, .f = e->type->kind == HIR_TY_FLOAT ? (double)(float)e->float_val
                                                                                    : e->float_val };
            return true;
        case HIR_EXPR_CAST: {
            ConstVal v;
            if (!eval_const(e->unary.operand, &v, why)) return false;
            if (is_complex_type(e->type)) {
                double re, im;
                complex_parts(v, e->unary.operand->type, &re, &im);
                *out = complex_const(e->type, re, im);
                return true;
            }
            if (v.is_complex) v = (ConstVal){ .is_float = true, .f = v.f };   // Only the real part
            if (is_long_double(e->type)) {
                *out = long_const(const_as_long(v, e->unary.operand->type));
            } else if (is_float_type(e->type)) {
                // From a `long double`, rounded once
                double f = v.is_long && e->type->kind == HIR_TY_FLOAT ? (float)v.ld : const_as_float(v, e->unary.operand->type);
                *out = (ConstVal){ .is_float = true, .f = e->type->kind == HIR_TY_FLOAT ? (double)(float)f : f };
            } else if (is_integer_type(e->type)) {
                long double f = const_as_long(v, NULL);
                if (v.is_float && e->type->kind == HIR_TY_BOOL) {
                    *out = (ConstVal){ .i = const_is_true(v) };
                } else if (v.is_float) {
                    if (!float_fits_int(f, e->type)) {
                        *why = "the value does not fit in the integer type";
                        return false;
                    }
                    unsigned long long bits = f >= 9223372036854775808.0L ? (unsigned long long)f
                                                                          : (unsigned long long)(long long)f;
                    *out = (ConstVal){ .i = const_wrap(e->type, bits) };
                } else {
                    *out = (ConstVal){ .i = const_wrap(e->type, (unsigned long long)v.i) };
                }
            } else {
                *why = is_wide_int(e->type) ? "constant expressions of `__int128` are not supported yet"
                                            : "only numeric casts can be evaluated at compile time";
                return false;
            }
            return true;
        }
        case HIR_EXPR_UNARY: {
            ConstVal v;
            if (!eval_const(e->unary.operand, &v, why)) return false;
            if (v.is_complex) {
                if (e->unary.op == TOKEN_MINUS) *out = complex_const(e->type, -v.f, -v.im);
                else *out = complex_const(e->type, v.f, e->unary.op == TOKEN_TILDE ? -v.im : v.im);
                return true;
            }
            switch (e->unary.op) {
                case TOKEN_MINUS:
                    if (v.is_long) *out = long_const(-v.ld);
                    else if (v.is_float) *out = (ConstVal){ .is_float = true, .f = -v.f };
                    else *out = (ConstVal){ .i = const_wrap(e->type, 0ULL - (unsigned long long)v.i) };
                    return true;
                case TOKEN_TILDE:
                    *out = (ConstVal){ .i = const_wrap(e->type, ~(unsigned long long)v.i) };
                    return true;
                case TOKEN_BANG:
                    *out = (ConstVal){ .i = !const_is_true(v) };
                    return true;
                default:
                    break;
            }
            break;
        }
        case HIR_EXPR_CONDITIONAL: {
            ConstVal c;   // The arm not taken may be invalid, as in `N ? 100 / N : 0`
            if (!eval_const(e->conditional.cond, &c, why)) return false;
            bool taken = const_is_true(c);
            return eval_const(taken ? e->conditional.then_expr : e->conditional.else_expr, out, why);
        }
        case HIR_EXPR_BINARY: {
            if (e->binary.op == TOKEN_MINUS && is_address_type(e->binary.lhs->type) &&
                is_address_type(e->binary.rhs->type)) {   // `&table[5] - table`
                InternedStr x, y;
                long long at_x, at_y;
                if (!eval_address(e->binary.lhs, &x, &at_x) || !eval_address(e->binary.rhs, &y, &at_y) || x != y) {
                    *why = "the distance between these addresses is not known at compile time";
                    return false;
                }
                size_t size = pointed_type(e->binary.lhs->type)->size;
                *out = (ConstVal){ .i = (at_x - at_y) / (long long)(size ? size : 1) };
                return true;
            }
            ConstVal a, b;
            if (!eval_const(e->binary.lhs, &a, why) || !eval_const(e->binary.rhs, &b, why)) return false;
            if (a.is_complex || b.is_complex) return eval_complex_binary(e, a, b, out, why);
            TokenType op = e->binary.op;
            if (op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) {
                bool x = const_is_true(a), y = const_is_true(b);
                *out = (ConstVal){ .i = op == TOKEN_AMP_AMP ? (x && y) : (x || y) };
                return true;
            }
            const HirType *lt = e->binary.lhs->type;
            if (a.is_long || b.is_long) {   // In `long double`, which both have
                long double x = const_as_long(a, lt), y = const_as_long(b, e->binary.rhs->type);
                switch (op) {
                    case TOKEN_PLUS:  *out = long_const(x + y); return true;
                    case TOKEN_MINUS: *out = long_const(x - y); return true;
                    case TOKEN_STAR:  *out = long_const(x * y); return true;
                    case TOKEN_SLASH: *out = long_const(x / y); return true;
                    case TOKEN_EQUAL_EQUAL: *out = (ConstVal){ .i = x == y }; return true;
                    case TOKEN_BANG_EQUAL:  *out = (ConstVal){ .i = x != y }; return true;
                    case TOKEN_LT:          *out = (ConstVal){ .i = x < y };  return true;
                    case TOKEN_LT_EQUAL:    *out = (ConstVal){ .i = x <= y }; return true;
                    case TOKEN_GT:          *out = (ConstVal){ .i = x > y };  return true;
                    case TOKEN_GT_EQUAL:    *out = (ConstVal){ .i = x >= y }; return true;
                    default: *why = "unsupported operator in a constant"; return false;
                }
            }
            if (a.is_float || b.is_float) {
                double x = const_as_float(a, lt), y = const_as_float(b, e->binary.rhs->type), r;
                switch (op) {
                    case TOKEN_PLUS:  r = x + y; break;
                    case TOKEN_MINUS: r = x - y; break;
                    case TOKEN_STAR:  r = x * y; break;
                    case TOKEN_SLASH: r = x / y; break;
                    case TOKEN_EQUAL_EQUAL: *out = (ConstVal){ .i = x == y }; return true;
                    case TOKEN_BANG_EQUAL:  *out = (ConstVal){ .i = x != y }; return true;
                    case TOKEN_LT:          *out = (ConstVal){ .i = x < y };  return true;
                    case TOKEN_LT_EQUAL:    *out = (ConstVal){ .i = x <= y }; return true;
                    case TOKEN_GT:          *out = (ConstVal){ .i = x > y };  return true;
                    case TOKEN_GT_EQUAL:    *out = (ConstVal){ .i = x >= y }; return true;
                    default: *why = "unsupported operator in a constant"; return false;
                }
                *out = (ConstVal){ .is_float = true, .f = e->type->kind == HIR_TY_FLOAT ? (double)(float)r : r };
                return true;
            }
            // Typeck gives both operands the common type (a shift: the left one's type)
            unsigned long long x = (unsigned long long)a.i, y = (unsigned long long)b.i;
            bool uns = lt->is_unsigned;
            long long r;
            switch (op) {
                case TOKEN_PLUS:  r = const_wrap(e->type, x + y); break;
                case TOKEN_MINUS: r = const_wrap(e->type, x - y); break;
                case TOKEN_STAR:  r = const_wrap(e->type, x * y); break;
                case TOKEN_SLASH:
                case TOKEN_PERCENT:
                    if (b.i == 0) { *why = "division by zero"; return false; }
                    if (uns) {
                        r = const_wrap(e->type, op == TOKEN_SLASH ? x / y : x % y);
                        break;
                    }
                    if (b.i == -1 && a.i == hir_int_normalize(lt, 1ULL << (lt->size * 8 - 1))) {
                        *why = lt->kind == HIR_TY_LONG ? "the result overflows `long`"
                                                       : "the result overflows `int`";
                        return false;
                    }
                    r = op == TOKEN_SLASH ? a.i / b.i : a.i % b.i;
                    break;
                case TOKEN_AMPERSAND: r = const_wrap(e->type, x & y); break;
                case TOKEN_PIPE:      r = const_wrap(e->type, x | y); break;
                case TOKEN_CARET:     r = const_wrap(e->type, x ^ y); break;
                case TOKEN_LSHIFT:
                case TOKEN_RSHIFT: {
                    bool count_uns = e->binary.rhs->type->is_unsigned;
                    if ((!count_uns && b.i < 0) || y >= lt->size * 8) {
                        *why = "shift count out of range";
                        return false;
                    }
                    if (op == TOKEN_LSHIFT) r = const_wrap(e->type, x << y);
                    else if (uns)           r = const_wrap(e->type, x >> y);
                    else                    r = a.i >> b.i;
                    break;
                }
                case TOKEN_EQUAL_EQUAL: r = a.i == b.i; break;
                case TOKEN_BANG_EQUAL:  r = a.i != b.i; break;
                case TOKEN_LT:          r = uns ? x < y : a.i < b.i;  break;
                case TOKEN_LT_EQUAL:    r = uns ? x <= y : a.i <= b.i; break;
                case TOKEN_GT:          r = uns ? x > y : a.i > b.i;  break;
                case TOKEN_GT_EQUAL:    r = uns ? x >= y : a.i >= b.i; break;
                default: *why = "unsupported operator in a constant"; return false;
            }
            *out = (ConstVal){ .i = r };
            return true;
        }
        default:
            break;
    }
    *why = "it must be a compile-time constant: a number, string literal, `sizeof`, "
           "or arithmetic on those";
    return false;
}

// Evaluates the integer constant expression `e` for `what` ("array size", ...)
static bool eval_int_constant_type(TypeChecker *tc, const AstExpr *e, const char *what,
                                   long long *out, HirType **type) {
    HirExpr *h = check_expr(tc, e);
    *type = h->type;
    if (h->type->kind == HIR_TY_ERROR) return false;
    char msg[128];
    if (!is_integer_type(h->type)) {
        snprintf(msg, sizeof(msg), "the %s must be an integer", what);
        diag_emit(tc->diag, DIAG_ERROR, e->span, msg, "not an integer");
        return false;
    }
    ConstVal v;
    const char *why = NULL;
    if (!eval_const(h, &v, &why)) {
        snprintf(msg, sizeof(msg), "the %s must be a constant", what);
        diag_emit(tc->diag, DIAG_ERROR, e->span, msg, why);
        return false;
    }
    *out = v.i;   // An unsigned value above LLONG_MAX is negative here
    return true;
}

static bool eval_int_constant(TypeChecker *tc, const AstExpr *e, const char *what, long long *out) {
    HirType *type;
    return eval_int_constant_type(tc, e, what, out, &type);
}

// The length of array type `ast_ty`, a constant expression. Computed on first use and
// kept in the AST, since a typedef is resolved again at each use; -1 after an error.
static long long array_length(TypeChecker *tc, const AstType *ast_ty, Span span) {
    if (ast_ty->array.cached_length) return ast_ty->array.cached_length;
    long long n = -1;
    if (!ast_ty->array.length) {
        diag_emit(tc->diag, DIAG_ERROR, span, "an array needs a size here", "missing array size");
    } else if (eval_int_constant(tc, ast_ty->array.length, "array size", &n)) {
        if (n <= 0) {
            diag_emit(tc->diag, DIAG_ERROR, ast_ty->array.length->span,
                      "array size must be greater than zero", "invalid array length");
            n = -1;
        } else if (n > 0x7fffffff) {
            diag_emit(tc->diag, DIAG_ERROR, ast_ty->array.length->span, "array is too large",
                      "the limit is 2147483647 elements");
            n = -1;
        }
    }
    ((AstType *)ast_ty)->array.cached_length = n;
    return n;
}

// The width of bit-field `af` of type `fty`, or -1 after an error
static int bit_field_width(TypeChecker *tc, const AstField *af, const HirType *fty) {
    char msg[192];
    if (!is_integer_type(fty)) {
        char tbuf[128];
        format_type_name(fty, tbuf, sizeof(tbuf));
        snprintf(msg, sizeof(msg), is_wide_int(fty) ? "an `%s` bit-field is not supported yet"
                                                    : "a bit-field must have an integer type, not `%s`", tbuf);
        diag_emit(tc->diag, DIAG_ERROR, af->span, msg, "invalid bit-field type");
        return -1;
    }
    long long w;
    if (!eval_int_constant(tc, af->bit_width, "bit-field width", &w)) return -1;
    int max = fty->kind == HIR_TY_BOOL ? 1 : (int)fty->size * 8;
    if (w < 0 || w > max) {
        snprintf(msg, sizeof(msg), "a bit-field of this type must be 0 to %d bits wide", max);
        diag_emit(tc->diag, DIAG_ERROR, af->bit_width->span, msg, "invalid width");
        return -1;
    }
    if (w == 0 && af->name) {
        diag_emit(tc->diag, DIAG_ERROR, af->bit_width->span, "a named bit-field cannot have zero width",
                  "invalid width");
        return -1;
    }
    return (int)w;
}

// Reports a new member of `sdef` whose name is taken: `name`, or for an anonymous member
// (`name` is NULL) any name inside its type `anon`, since those belong to `sdef` too
static void check_duplicate_members(TypeChecker *tc, const HirStructDef *sdef, InternedStr name,
                                    const HirType *anon, Span span) {
    if (name) {
        if (!find_member(sdef, name)) return;
        char msg[160];
        snprintf(msg, sizeof(msg), "duplicate member `%s`", name);
        diag_emit(tc->diag, DIAG_ERROR, span, msg, "already declared in this struct");
        return;
    }
    if (!anon || anon->kind != HIR_TY_STRUCT) return;   // An unnamed bit-field
    for (int i = 0; i < anon->struct_def->field_count; i++) {
        const HirField *f = &anon->struct_def->fields[i];
        check_duplicate_members(tc, sdef, f->name, f->type, f->span);
    }
}

// A flexible array member `T name[]`, field `f` of `d`: an array of length 0, whose
// elements are whatever was allocated after the struct
static HirType *flexible_array(TypeChecker *tc, const AstDecl *d, int f, bool has_others) {
    const AstField *af = &d->struct_decl.fields[f];
    const char *why = d->struct_decl.is_union                ? "not allowed in a union"
                    : f + 1 < d->struct_decl.field_count     ? "it must be the last member"
                    : !has_others                            ? "the struct needs another member before it"
                                                             : NULL;
    if (why) {
        diag_emit(tc->diag, DIAG_ERROR, af->span, "an array needs a size here", why);
        return tc->ty_error;
    }
    return resolve_unsized_array(tc, af->type, af->span);
}

// GNU `T name[0]`: like a flexible array member, but allowed anywhere in a struct
static bool is_zero_length_array(TypeChecker *tc, AstType *t) {
    if (t->kind != TYPE_ARRAY || !t->array.length || t->array.cached_length) return false;
    long long n;
    if (!eval_int_constant(tc, t->array.length, "array size", &n)) {
        t->array.cached_length = -1;   // Reported
        return false;
    }
    return n == 0;
}

// Lays out struct or union `sdef` from its definition `d`, as gcc does on x86-64: each
// member at the next multiple of its alignment, and each bit-field in the next bits
// that do not cross a boundary of its type's size. Unnamed bit-fields are padding:
// they leave no field behind and do not raise the alignment.
//
// `packed`, on the struct or on one member, drops the member's alignment to 1, and lets a
// bit-field cross any boundary. `aligned` on a member then raises it, and on the struct
// raises that of the whole. A struct inside a packed one keeps its own layout.
// `transparent_union` on `t`, which must be a union whose members are all pointers or
// integers of one size: an argument of any member's type is passed as its first member,
// which the System V ABI passes as it passes the union
static void make_transparent(TypeChecker *tc, const HirType *t, Span span) {
    const char *why = NULL;
    if (t->kind != HIR_TY_STRUCT || !t->struct_def->is_union) {
        why = "only a union can be transparent";
    } else if (!t->struct_def->is_complete || t->struct_def->field_count == 0) {
        why = "a transparent union needs members";
    } else {
        const HirStructDef *def = t->struct_def;
        for (int i = 0; i < def->field_count && !why; i++) {
            const HirType *f = def->fields[i].type;
            bool scalar = f->kind == HIR_TY_POINTER || (is_integer_type(f) && !def->fields[i].bit_width);
            if (!scalar || f->size != def->fields[0].type->size) {
                why = "the members of a transparent union must all be pointers or integers of the same size";
            }
        }
    }
    if (why) {
        diag_emit(tc->diag, DIAG_ERROR, span, why, "on this `transparent_union`");
        return;
    }
    t->struct_def->is_transparent = true;
}

// Argument `arg` (`ast`) for a parameter of transparent union `param`: converted to the type
// of the first member it can be assigned to, and then to the first member's type. NULL, with
// an error, if it fits none.
static HirExpr *transparent_arg(TypeChecker *tc, const HirType *param, const AstExpr *ast, HirExpr *arg) {
    const HirStructDef *def = param->struct_def;
    for (int i = 0; i < def->field_count; i++) {
        HirType *ft = def->fields[i].type;
        if (!is_assignable(ft, ast, arg->type)) continue;
        HirExpr *v = coerce_value(tc, arg, ft, ast->span);
        HirType *first = def->fields[0].type;
        if (i == 0 || types_equal(ft, first)) return v;
        HirExpr *cast = ARENA_NEW(tc->arena, HirExpr);
        cast->kind = HIR_EXPR_CAST;
        cast->span = v->span;
        cast->type = first;
        cast->unary.operand = v;
        return cast;
    }
    // The union is often anonymous: its members' types tell what it takes
    char types[256] = "", tbuf[96], fbuf[128], msg[448];
    for (int i = 0; i < def->field_count && strlen(types) < 160; i++) {
        format_type_name(def->fields[i].type, tbuf, sizeof(tbuf));
        snprintf(types + strlen(types), sizeof(types) - strlen(types), "%s`%s`", i ? ", " : "", tbuf);
    }
    format_type_name(arg->type, fbuf, sizeof(fbuf));
    snprintf(msg, sizeof(msg), "mismatched argument type: expected one of %s, found `%s`", types, fbuf);
    diag_emit(tc->diag, DIAG_ERROR, ast->span, msg, "this parameter is a transparent union");
    return NULL;
}

static void layout_struct(TypeChecker *tc, const AstDecl *d, HirStructDef *sdef) {
    int fcount = d->struct_decl.field_count;
    sdef->fields = ARENA_ARRAY(tc->arena, HirField, (size_t)(fcount > 0 ? fcount : 1));
    int n = 0;
    size_t bits = 0;       // Structs: the next free bit
    size_t largest = 0;    // Unions: the largest member
    size_t max_align = 1;
    bool all_packed = is_packed(d->struct_decl.attrs);

    for (int f = 0; f < fcount; f++) {
        const AstField *af = &d->struct_decl.fields[f];
        HirType *fty;
        if (af->type->kind == TYPE_ARRAY && !af->type->array.length) {
            fty = flexible_array(tc, d, f, n > 0);
        } else if (is_zero_length_array(tc, af->type)) {
            fty = resolve_ast_type(tc, af->type->array.elem, af->span);
            if (fty->kind != HIR_TY_ERROR && fty->kind != HIR_TY_VOID && !is_incomplete(fty)) {
                fty = make_array_type(tc->arena, fty, 0);
            }
        } else {
            fty = resolve_ast_type(tc, af->type, af->span);
        }
        if (fty->kind == HIR_TY_ERROR) continue;
        if (fty->kind == HIR_TY_VOID || is_incomplete(fty)) {
            char tbuf[160], msg[256];
            format_type_name(fty, tbuf, sizeof(tbuf));
            snprintf(msg, sizeof(msg), "field `%s` has incomplete type `%s`%s", af->name ? af->name : "",
                     tbuf, fty->kind == HIR_TY_STRUCT && fty->struct_def == sdef ? " (infinite size)" : "");
            diag_emit(tc->diag, DIAG_ERROR, af->span, msg, "incomplete type");
            continue;
        }
        sdef->field_count = n;   // Those before this one
        check_duplicate_members(tc, sdef, af->name, af->name ? NULL : fty, af->span);

        bool packed = all_packed || is_packed(af->attrs);
        size_t asked = largest_alignment(tc, af->attrs);
        size_t falign = packed ? 1 : fty->align;
        if (asked > falign) falign = asked;
        // `#pragma pack(N)`: no member is aligned to more than N, even if `aligned` asks for it
        size_t pack = (size_t)d->struct_decl.pack;
        if (pack && falign > pack) falign = pack;
        if (pack && asked > pack) asked = pack;
        // Even in a packed struct, the type of a bit-field aligns the whole struct then
        if (pack && af->bit_width && falign < (fty->align < pack ? fty->align : pack)) falign = fty->align < pack ? fty->align : pack;

        HirField hf = { .name = af->name, .type = fty, .span = af->span };
        if (af->bit_width) {
            int w = bit_field_width(tc, af, fty);
            if (w < 0) continue;
            size_t unit = fty->size * 8;
            if (sdef->is_union) {
                if ((size_t)(w + 7) / 8 > largest) largest = (size_t)(w + 7) / 8;
            } else {
                // An `aligned` typedef moves the boundaries, but not how many bytes may be spanned
                // Under `#pragma pack(N)`, gcc lets a bit-field cross the boundaries of its type,
                // and aligns its type to at most N
                size_t boundary = (pack && fty->align > pack ? pack : fty->align) * 8;
                if (asked) bits = align_up_sz(bits, asked * 8);
                if (w == 0) boundary = fty->align * 8;   // `int : 0` aligns fully, whatever the pack
                if (w == 0 || (!packed && !pack && (bits % boundary + (size_t)w + boundary - 1) / boundary > unit / boundary)) {
                    bits = align_up_sz(bits, boundary);
                }
                hf.offset = bits / unit * fty->size;
                hf.bit_offset = (int)(bits % unit);
                bits += (size_t)w;
            }
            hf.bit_width = w;
            if (!af->name) continue;
        } else if (sdef->is_union) {
            if (fty->size > largest) largest = fty->size;
        } else {
            hf.offset = align_up_sz((bits + 7) / 8, falign);
            bits = (hf.offset + fty->size) * 8;
        }
        if (falign > max_align) max_align = falign;
        sdef->fields[n++] = hf;
    }

    size_t asked = last_alignment(tc, d->struct_decl.attrs);
    if (asked > max_align) max_align = asked;
    sdef->field_count = n;
    sdef->align = max_align;
    sdef->size = align_up_sz(sdef->is_union ? largest : (bits + 7) / 8, max_align);
    sdef->is_complete = true;
    for (int i = 0; i < sdef->sized_later_count; i++) {
        sdef->sized_later[i]->size = sdef->size;
        sdef->sized_later[i]->align = sdef->align;
    }
    sdef->sized_later = NULL;
    sdef->sized_later_count = sdef->sized_later_cap = 0;
}

static Symbol *find_in_scope(Scope *s, InternedStr name) {
    for (int i = 0; i < s->count; i++) {
        if (s->symbols[i].name == name) return &s->symbols[i];
    }
    return NULL;
}

// The address of place `e`, if it is known before the program starts: part of a global
static bool eval_place(const HirExpr *e, InternedStr *symbol, long long *addend) {
    switch (e->kind) {
        case HIR_EXPR_VAR:
            *symbol = e->var.link_name;
            *addend = 0;
            return e->var.is_global && !e->var.is_thread_local;   // Each thread's is elsewhere
        case HIR_EXPR_FIELD:
            if (!eval_place(e->field.base, symbol, addend)) return false;
            *addend += (long long)e->field.field->offset;
            return true;
        case HIR_EXPR_DEREF:
            return eval_address(e->unary.operand, symbol, addend);
        default:
            return false;
    }
}

// Evaluates an address constant (C11 6.6): `f`, `&x`, `arr`, `&arr[2]`, `&s.field`, `arr + 1`,
// and gcc's `&&label`
static bool eval_address(const HirExpr *e, InternedStr *symbol, long long *addend) {
    if (e->type->kind == HIR_TY_ARRAY) return eval_place(e, symbol, addend);
    if (e->type->kind != HIR_TY_POINTER) return false;
    switch (e->kind) {
        case HIR_EXPR_INT_LIT:   // The null pointer: no symbol
            *symbol = NULL;
            *addend = e->int_val;
            return true;
        case HIR_EXPR_LABEL_ADDR:
        case HIR_EXPR_FUNC:
            *symbol = e->var.link_name;
            *addend = 0;
            return true;
        case HIR_EXPR_ADDR_OF:
            return eval_place(e->unary.operand, symbol, addend);
        case HIR_EXPR_CAST:
            return eval_address(e->unary.operand, symbol, addend);
        case HIR_EXPR_BINARY: {
            const HirExpr *base = e->binary.lhs;
            ConstVal n;
            const char *why = NULL;
            if ((e->binary.op != TOKEN_PLUS && e->binary.op != TOKEN_MINUS) ||
                !eval_address(base, symbol, addend) || !eval_const(e->binary.rhs, &n, &why)) {
                return false;
            }
            size_t size = pointed_type(base->type)->size;
            long long bytes = (long long)((unsigned long long)n.i * size);
            *addend += e->binary.op == TOKEN_PLUS ? bytes : -bytes;
            return true;
        }
        default:
            return false;
    }
}

// What messages call `g`
static const char *global_word(const HirGlobal *g) {
    return g->link_name == g->name ? "global" : "static";
}

// Whether `e` is the address of (a part of) a thread-local variable: `&tls`, `&tls.f`, `tls_array + 1`
static bool names_thread_local(const HirExpr *e) {
    switch (e->kind) {
        case HIR_EXPR_VAR: return e->var.is_thread_local;
        case HIR_EXPR_CAST: case HIR_EXPR_ADDR_OF: case HIR_EXPR_DEREF: return names_thread_local(e->unary.operand);
        case HIR_EXPR_FIELD: return names_thread_local(e->field.base);
        case HIR_EXPR_BINARY: return names_thread_local(e->binary.lhs) || names_thread_local(e->binary.rhs);
        default: return false;
    }
}

// Folds `value`, which initializes the `ty` at byte `offset` of `g`, into `out`
static bool fold_constant(TypeChecker *tc, const HirGlobal *g, HirType *ty, size_t offset, const HirExpr *value,
                          HirConstInit *out) {
    *out = (HirConstInit){ .kind = HIR_INIT_INT, .offset = offset, .type = ty };
    if (ty->kind == HIR_TY_ERROR || value->type->kind == HIR_TY_ERROR) return false;   // Reported

    // `const char *s = "..."` arrives as a pointer cast of the literal
    const HirExpr *lit = value;
    while (lit->kind == HIR_EXPR_CAST && lit->type->kind == HIR_TY_POINTER) lit = lit->unary.operand;
    if (lit->kind == HIR_EXPR_STRING_LIT && !is_integer_type(ty)) {
        out->kind = ty->kind == HIR_TY_ARRAY ? HIR_INIT_CHARS : HIR_INIT_STRING;
        out->str_val = lit->str_val;
        out->str_len = lit->str_len;
        return true;
    }
    // An address, also as an integer: `uintptr_t at = (uintptr_t)&x;`
    const HirExpr *address = value;
    while (is_integer_type(ty) && ty->size == 8 && address->kind == HIR_EXPR_CAST &&
           is_integer_type(address->type) && address->type->size == 8) address = address->unary.operand;
    if ((ty->kind == HIR_TY_POINTER || is_address_type(address->type)) &&
        eval_address(address, &out->str_val, &out->int_val) && 
        (out->str_val || out->int_val == 0 || lit->kind == HIR_EXPR_INT_LIT)) {
        if (out->str_val) out->kind = HIR_INIT_ADDR;   // Else a number: `(char *)NULL`, `(char *)1`
        return true;
    }

    ConstVal v;
    const char *why = NULL;
    if (!eval_const(value, &v, &why)) {
        char msg[256];
        if (names_thread_local(value)) why = "the address of a thread-local variable is different in each thread";
        snprintf(msg, sizeof(msg), "the initializer of %s `%s` is not a constant", global_word(g), g->name);
        diag_emit(tc->diag, DIAG_ERROR, value->span, msg, why);
        return false;
    }
    if (ty->kind == HIR_TY_POINTER && !is_func_ptr(ty) && (v.is_float || v.i != 0)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "a %s pointer can only be initialized to `0`, a string literal or an address",
                 global_word(g));
        diag_emit(tc->diag, DIAG_ERROR, value->span, msg, "not a null pointer constant");
        return false;
    }
    if (is_float_type(ty)) {
        out->kind = HIR_INIT_FLOAT;
        if (is_long_double(ty)) out->ld_val = ld_make(const_as_long(v, value->type));
        else out->float_val = const_as_float(v, value->type);
    } else {
        out->int_val = v.is_long ? (long long)v.ld : v.is_float ? (long long)v.f : v.i;
    }
    return true;
}

// The two halves of an `__int128` constant, which `item` sets. Constant expressions are
// 64-bit, so the value is one of another integer type converted to `__int128`, as in
// `__int128 n = -5;` or `unsigned __int128 m = ~0ULL;`.
static void fold_wide(TypeChecker *tc, const HirGlobal *g, const HirInitItem *item, ArenaVec *folded) {
    if (item->value->type->kind == HIR_TY_ERROR) return;   // Reported
    const HirExpr *from = item->value;
    while (from->kind == HIR_EXPR_CAST && is_wide_int(from->type)) from = from->unary.operand;
    ConstVal v;
    const char *why = "only a value of another integer type converted to `__int128` can be evaluated";
    bool ok = !is_wide_int(from->type) && eval_const(from, &v, &why);
    if (ok && v.is_float && !(v.f > -9223372036854775808.0 && v.f < 9223372036854775808.0)) {
        why = "a floating-point constant converted to `__int128` must fit in 64 bits";
        ok = false;
    }
    if (!ok) {
        char msg[256];
        snprintf(msg, sizeof(msg), "the initializer of %s `%s` is not a constant", global_word(g), g->name);
        diag_emit(tc->diag, DIAG_ERROR, item->value->span, msg, why);
        return;
    }
    long long lo = v.is_float ? (long long)const_as_long(v, NULL) : v.i;
    bool negative = v.is_float ? v.f < 0 : !from->type->is_unsigned && lo < 0;
    long long halves[2] = { lo, negative ? -1 : 0 };
    for (int k = 0; k < 2; k++) {
        if (halves[k] == 0) continue;
        ARENA_VEC_PUSH(tc->arena, *folded, HirConstInit) = (HirConstInit){
            .kind = HIR_INIT_INT, .offset = item->offset + 8 * (size_t)k, .type = tc->ty_ulong, .int_val = halves[k]
        };
    }
}

// The two parts of a complex constant, which `item` sets
static void fold_complex(TypeChecker *tc, const HirGlobal *g, const HirInitItem *item, ArenaVec *folded) {
    if (item->value->type->kind == HIR_TY_ERROR) return;   // Reported
    ConstVal v;
    const char *why = NULL;
    if (!eval_const(item->value, &v, &why)) {
        char msg[256];
        snprintf(msg, sizeof(msg), "the initializer of %s `%s` is not a constant", global_word(g), g->name);
        diag_emit(tc->diag, DIAG_ERROR, item->value->span, msg, why);
        return;
    }
    double re, im;
    complex_parts(v, item->value->type, &re, &im);
    HirType *part = complex_elem(item->type);
    for (int k = 0; k < 2; k++) {
        ARENA_VEC_PUSH(tc->arena, *folded, HirConstInit) = (HirConstInit){
            .kind = HIR_INIT_FLOAT, .offset = item->offset + (size_t)k * part->size, .type = part,
            .float_val = k ? im : re
        };
    }
}

static int compare_init_offsets(const void *a, const void *b) {
    size_t x = ((const HirConstInit *)a)->offset, y = ((const HirConstInit *)b)->offset;
    return x < y ? -1 : x > y;
}

// Adds the bytes that bit-field `item` with value `v` sets
static void fold_bits(TypeChecker *tc, const HirInitItem *item, long long v, ArenaVec *folded) {
    unsigned long long left = (unsigned long long)v;
    if (item->bit_width < 64) left &= (1ULL << item->bit_width) - 1;
    size_t byte = item->offset + (size_t)item->bit_offset / 8;
    for (int shift = item->bit_offset % 8; left; shift = 0, byte++) {
        ARENA_VEC_PUSH(tc->arena, *folded, HirConstInit) = (HirConstInit){
            .kind = HIR_INIT_INT, .offset = byte, .type = tc->ty_uchar, .int_val = (long long)((left << shift) & 0xff)
        };
        left >>= 8 - shift;
    }
}

// Checks the initializer of `g` against its type and folds it into `g`
static void fold_global_init(TypeChecker *tc, const AstExpr *init, bool is_unsized, HirGlobal *g) {
    HirType *ty = g->type;
    init = unwrap_scalar_init(ty, is_unsized ? init : unwrap_compound(tc, ty, init));
    ArenaVec items = {0};
    if (needs_init_list(ty, init)) {
        if (!check_init_list(tc, ty, is_unsized, init, global_word(g), &items)) return;
    } else {
        ARENA_VEC_PUSH(tc->arena, items, HirInitItem) = (HirInitItem){
            .type = ty, .value = check_init_value(tc, ty, init, NULL, global_word(g))
        };
    }

    const HirInitItem *all = items.data;
    ArenaVec folded = {0};
    for (size_t i = 0; i < items.len; i++) {
        HirConstInit c;
        if (is_complex_type(all[i].type)) {
            fold_complex(tc, g, &all[i], &folded);
            continue;
        }
        if (is_wide_int(all[i].type)) {
            fold_wide(tc, g, &all[i], &folded);
            continue;
        }
        if (!fold_constant(tc, g, all[i].type, all[i].offset, all[i].value, &c)) continue;
        if (c.kind == HIR_INIT_INT && c.int_val == 0) continue;   // Zero already
        if (all[i].bit_width) {
            fold_bits(tc, &all[i], c.int_val, &folded);
            continue;
        }
        ARENA_VEC_PUSH(tc->arena, folded, HirConstInit) = c;
    }
    if (folded.len > 1) qsort(folded.data, folded.len, sizeof(HirConstInit), compare_init_offsets);
    // Only bit-fields can share a byte
    HirConstInit *inits = folded.data;
    size_t kept = 0;
    for (size_t i = 0; inits && i < folded.len; i++) {
        if (kept > 0 && inits[kept - 1].offset == inits[i].offset) inits[kept - 1].int_val |= inits[i].int_val;
        else inits[kept++] = inits[i];
    }
    folded.len = kept;
    g->inits = folded.data;
    g->init_count = (int)folded.len;
}

static HirGlobal *find_global(TypeChecker *tc, InternedStr name) {
    HirGlobal *globals = tc->globals.data;
    for (size_t i = 0; i < tc->globals.len; i++) {
        if (globals[i].link_name == name) return &globals[i];   // Not a `static` local
    }
    return NULL;
}

static void report_conflicting_types(TypeChecker *tc, InternedStr name, const HirType *was,
                                     const HirType *now, Span span) {
    char wbuf[160], nbuf[160], msg[420];
    format_type_name(was, wbuf, sizeof(wbuf));
    format_type_name(now, nbuf, sizeof(nbuf));
    snprintf(msg, sizeof(msg), "conflicting types for `%s`: declared as `%s`, now `%s`", name, wbuf, nbuf);
    diag_emit(tc->diag, DIAG_ERROR, span, msg, "redeclared with a different type");
}

// The same array type, but for a length only one of them gives: `int[]` and `int[4]`
static bool types_equal_unsized(const HirType *a, const HirType *b) {
    return a->kind == HIR_TY_ARRAY && b->kind == HIR_TY_ARRAY &&
           (a->array.length == 0) != (b->array.length == 0) && types_equal(a->array.elem, b->array.elem);
}

// `extern int x __attribute__((alias("y")));`: `x` names global `y`, which must be declared
// before it, so that every use of `x` is one of `y`, and the safety checks see one variable.
// `earlier` is an earlier declaration of `x`.
static void declare_global_alias(TypeChecker *tc, const AstDecl *d, HirType *ty, Symbol *earlier) {
    char msg[512];
    if (earlier && !earlier->is_alias) {
        snprintf(msg, sizeof(msg), "`%s` must be an alias in its first declaration", d->name);
        diag_emit(tc->diag, DIAG_ERROR, d->sym.alias_span, msg, "an earlier declaration made it a variable of its own");
        return;
    }
    if (d->var.init || (earlier && d->storage != STORAGE_EXTERN)) {
        snprintf(msg, sizeof(msg), "`%s` is an alias, so it cannot be defined", d->name);
        diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "its target's definition is its own");
        return;
    }
    if (earlier) {   // A later declaration of an alias
        if (!types_equal(earlier->type, ty)) report_conflicting_types(tc, d->name, earlier->type, ty, d->span);
        return;
    }
    Symbol *target = lookup_in_current_scope(tc, d->sym.alias);
    if (!target || target->kind != SYM_VAR || !target->is_global) {
        snprintf(msg, sizeof(msg), "the alias target `%s` of `%s` must be a variable declared before it", d->sym.alias, d->name);
        diag_emit(tc->diag, DIAG_ERROR, d->sym.alias_span, msg, "not a global variable declared earlier");
        return;
    }
    if (!types_equal(target->type, ty) || target->is_thread_local != d->var.is_thread_local) {
        char want[128], got[128];
        format_type_name(target->type, want, sizeof(want));
        format_type_name(ty, got, sizeof(got));
        snprintf(msg, sizeof(msg), "`%s` has type `%s`, and its alias target `%s` type `%s`", d->name, got, d->sym.alias, want);
        diag_emit(tc->diag, DIAG_ERROR, d->sym.alias_span, msg, "an alias needs its target's type");
        return;
    }
    insert_symbol(tc, (Symbol){
        .name = d->name, .kind = SYM_VAR, .type = target->type, .is_global = true,
        .is_thread_local = target->is_thread_local, .link_name = target->link_name, .is_alias = true, .span = d->span
    });
    ARENA_VEC_PUSH(tc->arena, tc->aliases, PendingAlias) = (PendingAlias){
        .name = d->name, .link_name = d->name, .target = target->link_name, .span = d->sym.alias_span,
        .is_static = d->storage == STORAGE_STATIC, .is_weak = d->sym.is_weak
    };
}

// The function aliases, once every function is declared: each names its target's function,
// which must be defined in this file. Chains of them are followed.
static void resolve_function_aliases(TypeChecker *tc) {
    PendingAlias *pending = tc->aliases.data;
    char msg[512];
    for (bool progress = true; progress;) {
        progress = false;
        for (size_t i = 0; i < tc->aliases.len; i++) {
            PendingAlias *a = &pending[i];
            if (!a->is_function || a->is_resolved) continue;
            Symbol *alias = lookup_in_current_scope(tc, a->name);
            Symbol *target = lookup_in_current_scope(tc, a->target);
            bool waits = false;   // Its target is an alias that is not resolved yet
            for (size_t k = 0; k < tc->aliases.len; k++) {
                waits = waits || (k != i && pending[k].is_function && !pending[k].is_resolved && pending[k].name == a->target);
            }
            if (waits && a->target != a->name) continue;
            a->is_resolved = true;
            progress = true;
            if (!alias || alias->kind != SYM_FUNC) continue;
            if (a->target == a->name) {
                snprintf(msg, sizeof(msg), "`%s` is an alias of itself", a->name);
                diag_emit(tc->diag, DIAG_ERROR, a->span, msg, "an alias needs a function with a body");
                continue;
            }
            if (!target || target->kind != SYM_FUNC) {
                snprintf(msg, sizeof(msg), "the alias target `%s` of `%s` is not a function in this file", a->target, a->name);
                diag_emit(tc->diag, DIAG_ERROR, a->span, msg, "unknown function");
                continue;
            }
            if (!types_equal(alias->type, target->type)) {
                char want[128], got[128];
                format_type_name(target->type, want, sizeof(want));
                format_type_name(alias->type, got, sizeof(got));
                snprintf(msg, sizeof(msg), "`%s` has type `%s`, and its alias target `%s` type `%s`", a->name, got, a->target, want);
                diag_emit(tc->diag, DIAG_ERROR, a->span, msg, "an alias needs its target's type");
                continue;
            }
            if (alias->is_defined) {
                snprintf(msg, sizeof(msg), "`%s` cannot have both a body and `alias`", a->name);
                diag_emit(tc->diag, DIAG_ERROR, a->span, msg, "an alias names another function's body");
                continue;
            }
            if (!target->is_defined) {
                snprintf(msg, sizeof(msg), "`%s` is an alias of `%s`, which is not defined in this file", a->name, a->target);
                diag_emit(tc->diag, DIAG_ERROR, a->span, msg, "its target needs a body here");
                continue;
            }
            alias->func_def = target->func_def;
            alias->is_alias = alias->is_defined = true;
            ARENA_VEC_PUSH(tc->arena, tc->hir_aliases, HirAlias) = (HirAlias){
                .name = a->link_name, .target = target->func_def->link_name, .is_function = true,
                .is_static = a->is_static, .is_weak = a->is_weak
            };
        }
    }
    for (size_t i = 0; i < tc->aliases.len; i++) {   // Left waiting for each other
        if (!pending[i].is_function || pending[i].is_resolved) continue;
        snprintf(msg, sizeof(msg), "`%s` is an alias of itself, through other aliases", pending[i].name);
        diag_emit(tc->diag, DIAG_ERROR, pending[i].span, msg, "an alias needs a function with a body");
        pending[i].is_resolved = true;
    }
}

// Whether every byte of `g` is zero
static bool is_zero_filled(const HirGlobal *g) {
    for (int i = 0; i < g->init_count; i++) {
        const HirConstInit *c = &g->inits[i];
        uint64_t bits = 0;   // Of a float: -0.0 is not zero bytes
        if (c->kind == HIR_INIT_FLOAT && is_long_double(c->type)) {
            for (int b = 0; b < 10; b++) bits |= c->ld_val.bytes[b];
        } else if (c->kind == HIR_INIT_FLOAT) {
            memcpy(&bits, &c->float_val, sizeof(bits));
        }
        if (c->kind == HIR_INIT_INT ? c->int_val != 0 : c->kind != HIR_INIT_FLOAT || bits != 0) return false;
    }
    return true;
}

// Whether an object of type `ty` is read-only: `const`, or an array of them
static bool is_const_object(const HirType *ty) {
    while (ty->kind == HIR_TY_ARRAY) ty = ty->array.elem;
    return ty->is_const;
}

// The variable aliases' targets must be defined in this file; and the sections that
// `section` names get gcc's flags: code, read-only data, writable data, or zero-filled for a
// `.bss` one. One section cannot hold two kinds.
static void check_symbol_attributes(TypeChecker *tc, HirFunction **funcs, int fn_count) {
    char msg[320];
    const PendingAlias *pending = tc->aliases.data;
    for (size_t i = 0; i < tc->aliases.len; i++) {
        const PendingAlias *a = &pending[i];
        if (a->is_function) continue;
        const HirGlobal *g = find_global(tc, a->target);
        if (!g || g->is_extern) {
            snprintf(msg, sizeof(msg), "`%s` is an alias of `%s`, which is not defined in this file", a->name, a->target);
            diag_emit(tc->diag, DIAG_ERROR, a->span, msg, "its target needs a definition here");
            continue;
        }
        ARENA_VEC_PUSH(tc->arena, tc->hir_aliases, HirAlias) = (HirAlias){
            .name = a->link_name, .target = a->target, .is_static = a->is_static, .is_weak = a->is_weak
        };
    }

    typedef struct { InternedStr section, name; const char *flags; } Placed;
    ArenaVec placed = {0};
    HirGlobal *globals = tc->globals.data;
    for (int i = 0; i < fn_count + (int)tc->globals.len; i++) {
        Placed p;
        Span span;
        if (i < fn_count) {
            const HirFunction *fn = funcs[i];
            if (!fn->section || !fn->body) continue;
            p = (Placed){ fn->section, fn->name, "\"ax\",@progbits" };
            span = fn->span;
        } else {
            HirGlobal *g = &globals[i - fn_count];
            if (!g->section || g->is_extern) continue;
            const char *s = g->section;
            bool is_bss = strncmp(s, ".bss", 4) == 0 && (s[4] == '\0' || s[4] == '.');
            bool has_relocs = false;
            for (int k = 0; k < g->init_count; k++) {
                has_relocs = has_relocs || g->inits[k].kind == HIR_INIT_ADDR || g->inits[k].kind == HIR_INIT_STRING;
            }
            if (is_bss && !is_zero_filled(g)) {
                snprintf(msg, sizeof(msg), "`%s` has a value, so it cannot go in zero-filled section `%s`", g->name, s);
                diag_emit(tc->diag, DIAG_ERROR, g->span, msg, "a `.bss` section holds no data");
                continue;
            }
            // In a position-independent program, addresses in it are set when it is loaded
            g->section_flags = is_bss ? "\"aw\",@nobits"
                               : is_const_object(g->type) && !has_relocs ? "\"a\",@progbits" : "\"aw\",@progbits";
            p = (Placed){ g->section, g->name, g->section_flags };
            span = g->span;
        }
        const Placed *seen = placed.data;
        bool conflict = false;
        for (size_t k = 0; seen && k < placed.len && !conflict; k++) {
            if (seen[k].section != p.section || strcmp(seen[k].flags, p.flags) == 0) continue;
            static const char *const kinds[][2] = {
                { "\"ax\",@progbits", "code" }, { "\"a\",@progbits", "read-only data" },
                { "\"aw\",@progbits", "writable data" }, { "\"aw\",@nobits", "zero-filled data" }
            };
            const char *was = "", *is = "";
            for (int j = 0; j < 4; j++) {
                if (strcmp(kinds[j][0], seen[k].flags) == 0) was = kinds[j][1];
                if (strcmp(kinds[j][0], p.flags) == 0) is = kinds[j][1];
            }
            snprintf(msg, sizeof(msg), "`%s` is %s, and cannot share section `%s` with `%s`, which is %s", p.name, is,
                     p.section, seen[k].name, was);
            diag_emit(tc->diag, DIAG_ERROR, span, msg, "section type conflict");
            conflict = true;
        }
        if (!conflict) ARENA_VEC_PUSH(tc->arena, placed, Placed) = p;
    }
}

// `weak` is for a symbol other files see: gcc refuses it on a `static` one
static void report_static_weak(TypeChecker *tc, InternedStr name, bool is_static_weak, Span span) {
    if (!is_static_weak) return;
    char msg[160];
    snprintf(msg, sizeof(msg), "`%s` cannot be both `static` and `weak`", name);
    diag_emit(tc->diag, DIAG_ERROR, span, msg, "a weak symbol must be visible to other files");
}

// Type-checks a global variable, folds its initializer, and makes it visible to the
// declarations after it. `extern int x;` declares one defined elsewhere (or later in
// this file); a definition can follow it. Two definitions are an error, even
// `int x; int x;`, which C would merge.
static void check_global(TypeChecker *tc, const AstDecl *d) {
    // `extern int x = 1;` is a definition
    bool is_extern = d->storage == STORAGE_EXTERN && !d->var.init;
    // `int x[] = ...` takes its length from the list; `extern int x[];` leaves it unknown
    bool is_unsized = (d->var.init || is_extern) && d->var.type->kind == TYPE_ARRAY && !d->var.type->array.length;
    HirType *ty = is_unsized ? resolve_unsized_array(tc, d->var.type, d->span)
                             : resolve_ast_type(tc, d->var.type, d->span);
    ty = variable_type(tc, ty, d->var.attrs);
    if (ty->kind == HIR_TY_FUNC) {
        diag_emit(tc->diag, DIAG_ERROR, d->span,
                  "declaring a function with a typedef of a function type is not supported yet",
                  "write out the parameter list");
        ty = tc->ty_error;
    } else if (!is_extern && !reject_long_double(tc, ty, d->span, "a `%s` variable")) {
        ty = tc->ty_error;
    } else if (ty->kind != HIR_TY_ERROR && (ty->kind == HIR_TY_VOID || (!is_extern && is_incomplete(ty)))) {
        if (ty->kind == HIR_TY_VOID) {
            diag_emit(tc->diag, DIAG_ERROR, d->span, "a variable cannot have type `void`", "invalid type");
        } else {
            report_incomplete(tc, ty, d->span, "a global variable needs a complete type");
        }
        ty = tc->ty_error;
    }

    bool tls = d->var.is_thread_local;
    HirGlobal def = {
        .name = d->name, .link_name = d->name, .type = ty, .span = d->span,
        .is_extern = is_extern, .has_initializer = d->var.init != NULL,
        .is_static = d->storage == STORAGE_STATIC, .is_thread_local = tls,
        .is_weak = d->sym.is_weak, .section = d->sym.section
    };
    if (d->sym.section && tls) {
        diag_emit(tc->diag, DIAG_ERROR, d->sym.section_span, "`section` is not supported on a thread-local variable",
                  "it goes in `.tdata` or `.tbss`");
    }
    Symbol *earlier = find_in_scope(tc->current_scope, d->name);
    if (d->sym.alias || (earlier && earlier->is_alias)) {
        declare_global_alias(tc, d, ty, earlier);
        return;
    }
    Symbol *prev = find_in_scope(tc->current_scope, d->name);
    if (prev && prev->kind == SYM_VAR && prev->is_global && prev->is_thread_local != tls) {
        char msg[160];
        snprintf(msg, sizeof(msg), "`%s` was declared %sthread-local, and is %s here", d->name,
                 prev->is_thread_local ? "" : "not ", tls ? "thread-local" : "not");
        diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "declare it the same way each time");
        return;
    }
    if (prev) {
        HirGlobal *g = find_global(tc, d->name);
        // `int n;` is a tentative definition: with `int n = 5;` before or after it, that is
        // the definition, and without one `n` is zero
        if (prev->kind == SYM_FUNC || !prev->is_global || (g && g->has_initializer && d->var.init)) {
            char msg[256];
            snprintf(msg, sizeof(msg), "`%s` is already defined as %s", d->name,
                     prev->kind == SYM_FUNC ? "a function"
                     : prev->kind == SYM_ENUMERATOR ? "an enumerator" : "a global variable");
            diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "redefined here");
            return;
        }
        if (d->var.init && ty->kind != HIR_TY_ERROR) {
            fold_global_init(tc, d->var.init, is_unsized, &def);
            g = find_global(tc, d->name);   // A compound literal in it adds a global
        }
        if (g && types_equal_unsized(prev->type, ty)) {
            // One of them gives the length: from here on both have it
            if (ty->array.length == 0) ty = prev->type;
            else prev->type = g->type = with_alignment(tc, ty, g->type->align);
        }
        if (!types_equal(prev->type, ty)) {
            report_conflicting_types(tc, d->name, prev->type, ty, d->span);
            return;
        }
        if (!g) return;   // Its first declaration was invalid
        // Either declaration can raise the alignment
        if (ty->align > g->type->align) g->type = with_alignment(tc, g->type, ty->align);
        else ty = with_alignment(tc, ty, g->type->align);
        if (d->storage == STORAGE_STATIC) g->is_static = true;
        g->is_weak = g->is_weak || d->sym.is_weak;
        if (d->sym.section && g->section && d->sym.section != g->section) {
            char msg[256];
            snprintf(msg, sizeof(msg), "`%s` was given section `%s` before, and `%s` here", d->name, g->section, d->sym.section);
            diag_emit(tc->diag, DIAG_ERROR, d->sym.section_span, msg, "conflicting section");
        }
        if (!g->section) g->section = d->sym.section;
        report_static_weak(tc, d->name, g->is_static && g->is_weak, d->span);
        if (is_extern) return;
        // The definition of an earlier `extern` declaration, or a tentative one
        g->is_extern = false;
        g->type = ty;
        prev->type = ty;
        if (!d->var.init && g->has_initializer) return;
        g->span = d->span;
        g->has_initializer = d->var.init != NULL;
        g->inits = def.inits;
        g->init_count = def.init_count;
        return;
    }

    // Declared even when invalid, so its uses do not report it as missing, and before its
    // initializer, which may take its address: `struct List head = { &head };`
    insert_symbol(tc, (Symbol){
        .name = d->name,
        .kind = SYM_VAR,
        .type = ty,
        .is_global = true,
        .is_thread_local = tls,
        .link_name = d->name,
        .span = d->span
    });
    if (ty->kind == HIR_TY_ERROR) return;
    if (d->var.init) fold_global_init(tc, d->var.init, is_unsized, &def);
    ARENA_VEC_PUSH(tc->arena, tc->globals, HirGlobal) = def;
}

// A `static` variable inside a function: a global that only its block can name
static void define_static_local(TypeChecker *tc, const AstStmt *stmt, HirType *ty, bool is_unsized) {
    char symbol[256];
    snprintf(symbol, sizeof(symbol), "%.200s.%d", stmt->var_decl.name, tc->static_count++);
    HirGlobal def = {
        .name = stmt->var_decl.name, .link_name = intern_cstr(tc->interner, symbol),
        .type = ty, .is_static = true, .is_thread_local = stmt->var_decl.is_thread_local, .span = stmt->span,
        .section = stmt->var_decl.section
    };
    insert_symbol(tc, (Symbol){
        .name = def.name, .kind = SYM_VAR, .type = ty, .is_global = true,
        .is_thread_local = def.is_thread_local, .link_name = def.link_name, .span = stmt->span
    });
    if (ty->kind == HIR_TY_ERROR) return;
    if (stmt->var_decl.init) fold_global_init(tc, stmt->var_decl.init, is_unsized, &def);
    ARENA_VEC_PUSH(tc->arena, tc->globals, HirGlobal) = def;
}

// Whether `d` declares a function with a typedef of a function type
static bool declares_function(TypeChecker *tc, const AstDecl *d) {
    if (d->kind == DECL_FUNCTION) return true;
    if (d->kind != DECL_VAR || (d->var.type->kind != TYPE_TYPEDEF_NAME && d->var.type->kind != TYPE_TYPEOF)) return false;
    const HirType *ty = resolve_ast_type(tc, d->var.type, d->span);
    return ty && ty->kind == HIR_TY_FUNC;
}

// The priority of `constructor(N)` or `destructor(N)`: -1 for none, or after an error
static int init_priority(TypeChecker *tc, const AstExpr *e) {
    long long n = 0;
    if (!e || !eval_int_constant(tc, e, "priority", &n)) return -1;
    if (n < 0 || n > 65535) {
        diag_emit(tc->diag, DIAG_ERROR, e->span, "a priority must be from 0 to 65535", "out of range");
        return -1;
    }
    return (int)n;
}

// Registers function declaration `d`. A function may be declared any number of times
// with the same type, and defined once; calls use the first declaration.
static HirFunction *declare_function(TypeChecker *tc, const AstDecl *d) {
    bool by_typedef = d->kind == DECL_VAR;   // `handler_fn on_signal;`
    bool has_body = !by_typedef && d->func.body;
    HirType *fty = resolve_ast_type(tc, by_typedef ? d->var.type : d->func.type, d->span);
    HirFunction *fn = ARENA_NEW(tc->arena, HirFunction);
    fn->name = d->name;
    fn->link_name = d->asm_name ? d->asm_name : d->name;
    fn->is_static = d->storage == STORAGE_STATIC;
    fn->span = d->span;
    fn->is_noreturn = !by_typedef && d->func.is_noreturn;
    fn->has_volatile = !by_typedef && d->func.has_volatile;
    const AstInitAttrs *init = &d->sym;
    fn->is_constructor = init->is_constructor;
    fn->is_destructor = init->is_destructor;
    fn->is_weak = init->is_weak;
    fn->ctor_priority = init_priority(tc, init->ctor_priority);
    fn->dtor_priority = init_priority(tc, init->dtor_priority);
    fn->section = init->section;
    if (init->alias) {
        if (has_body) {
            char msg[160];
            snprintf(msg, sizeof(msg), "`%s` cannot have both a body and `alias`", d->name);
            diag_emit(tc->diag, DIAG_ERROR, init->alias_span, msg, "an alias names another function's body");
        } else {
            ARENA_VEC_PUSH(tc->arena, tc->aliases, PendingAlias) = (PendingAlias){
                .name = d->name, .link_name = fn->link_name, .target = init->alias, .span = init->alias_span,
                .is_function = true, .is_static = fn->is_static, .is_weak = fn->is_weak
            };
        }
    }
    fn->return_type = tc->ty_error;
    if (fty->kind == HIR_TY_FUNC) {
        if ((fn->is_constructor || fn->is_destructor) && (fty->func.param_count > 0 || fty->func.is_variadic)) {
            diag_emit(tc->diag, DIAG_ERROR, d->span,
                      fn->is_constructor ? "a constructor cannot have parameters" : "a destructor cannot have parameters",
                      "it is called with no arguments");
        }
        fn->return_type = fty->func.ret;
        fn->param_count = fty->func.param_count;
        fn->is_variadic = fty->func.is_variadic;
        fn->params = ARENA_ARRAY(tc->arena, HirParam, (size_t)(fn->param_count + 1));
        for (int p = 0; p < fn->param_count; p++) {
            fn->params[p].name = by_typedef ? NULL : d->func.type->func.params[p].name;
            fn->params[p].type = fty->func.params[p];
            fn->params[p].local_id = (uint32_t)p;
        }
    }

    Symbol *prev = lookup_in_current_scope(tc, d->name);
    if (!prev) {
        report_static_weak(tc, fn->name, fn->is_static && fn->is_weak, d->span);
        insert_symbol(tc, (Symbol){
            .name = fn->name,
            .kind = SYM_FUNC,
            .type = fty,
            .func_def = fn,
            .is_defined = has_body,
            .span = fn->span
        });
        return fn;
    }

    if (prev->kind != SYM_FUNC) {
        char msg[160];
        snprintf(msg, sizeof(msg), "`%s` is already defined as an enumerator", d->name);
        diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "redefined here");
        return fn;
    }

    HirFunction *first = prev->func_def;
    if (!types_equal(prev->type, fty)) {
        report_conflicting_types(tc, d->name, prev->type, fty, d->span);
    } else if (prev->is_defined && has_body) {
        char msg[160];
        snprintf(msg, sizeof(msg), "redefinition of function `%s`", d->name);
        diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "already defined");
    } else if (d->asm_name && first->link_name != first->name && first->link_name != d->asm_name) {
        diag_emit(tc->diag, DIAG_ERROR, d->span, "this `__asm__` label differs from an earlier one",
                  "conflicting symbol name");
    }
    // One symbol and linkage for every declaration
    if (d->asm_name) first->link_name = d->asm_name;
    first->is_static = first->is_static || fn->is_static;
    fn->link_name = first->link_name;
    fn->is_static = first->is_static;
    first->is_noreturn = first->is_noreturn || fn->is_noreturn;
    fn->is_noreturn = first->is_noreturn;
    // `constructor` on any declaration counts for the definition
    first->is_constructor = first->is_constructor || fn->is_constructor;
    first->is_destructor = first->is_destructor || fn->is_destructor;
    if (fn->ctor_priority >= 0) first->ctor_priority = fn->ctor_priority;
    if (fn->dtor_priority >= 0) first->dtor_priority = fn->dtor_priority;
    fn->is_constructor = first->is_constructor;
    fn->is_destructor = first->is_destructor;
    fn->ctor_priority = first->ctor_priority;
    fn->dtor_priority = first->dtor_priority;
    first->is_weak = first->is_weak || fn->is_weak;
    fn->is_weak = first->is_weak;
    if (fn->section && first->section && fn->section != first->section) {
        char msg[256];
        snprintf(msg, sizeof(msg), "`%s` was given section `%s` before, and `%s` here", d->name, first->section, fn->section);
        diag_emit(tc->diag, DIAG_ERROR, init->section_span, msg, "conflicting section");
    }
    if (!first->section) first->section = fn->section;
    fn->section = first->section;
    report_static_weak(tc, fn->name, fn->is_static && fn->is_weak, d->span);
    prev->is_defined = prev->is_defined || has_body;
    return fn;
}

// A definition's parameters are its locals: each needs a name and a complete type
static void check_definition_signature(TypeChecker *tc, const AstDecl *d, HirFunction *fn) {
    for (int p = 0; p < fn->param_count; p++) {
        const AstField *param = &d->func.type->func.params[p];
        if (!param->name) {
            char msg[128];
            snprintf(msg, sizeof(msg), "parameter %d of `%s` needs a name", p + 1, d->name);
            diag_emit(tc->diag, DIAG_ERROR, param->span, msg, "unnamed parameter");
            fn->params[p].name = intern_cstr(tc->interner, "<unnamed>");
        }
        if (is_incomplete(fn->params[p].type)) {
            report_incomplete(tc, fn->params[p].type, param->span, "a parameter needs a complete type");
        }
        reject_long_double(tc, fn->params[p].type, param->span, "a `%s` parameter");
        reject_float128_struct(tc, fn->params[p].type, param->span, "this parameter");
    }
    const HirType *ret = fn->return_type;
    reject_long_double(tc, ret, d->span, "returns `%s`");
    reject_float128_struct(tc, ret, d->span, "the return value");
    if (ret->kind != HIR_TY_VOID && ret->kind != HIR_TY_ERROR && is_incomplete(ret)) {
        report_incomplete(tc, ret, d->span, "the return type needs to be complete");
    }
}

// Registers a struct or union definition and lays it out
static void define_struct(TypeChecker *tc, const AstDecl *d) {
    const char *kw = d->struct_decl.is_union ? "union" : "struct";
    long at = find_struct_index(tc, d->name);
    // A definition in a block makes a new type, which hides one of an enclosing scope
    if (at >= 0 && tc->current_scope->parent && (size_t)at < tc->current_scope->tag_mark) at = -1;
    HirStructDef *sdef = at < 0 ? NULL : ((HirStructDef **)tc->tags.data)[at];
    if (sdef && (sdef->is_defined || sdef->is_union != d->struct_decl.is_union)) {
        char msg[160];
        if (sdef->is_defined) snprintf(msg, sizeof(msg), "redefinition of `%s %s`", kw, d->name);
        else snprintf(msg, sizeof(msg), "`%s` is declared as a %s, not a %s", d->name,
                      sdef->is_union ? "union" : "struct", kw);
        diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "redefined here");
        return;
    }
    if (!sdef) sdef = declare_struct(tc, d->name, d->struct_decl.is_union, d->span);
    sdef->is_defined = true;
    sdef->is_anonymous = d->struct_decl.is_anonymous;
    sdef->in_block = tc->current_scope->parent != NULL;
    sdef->span = d->span;
    // Fields and byte offsets now, in declaration order, so that a later
    // `typedef struct S arr[1];` sees a complete type (structs nested in a
    // definition come before it)
    layout_struct(tc, d, sdef);
    if (d->struct_decl.is_transparent) {
        HirType t = { .kind = HIR_TY_STRUCT, .struct_def = sdef };
        make_transparent(tc, &t, d->span);
    }
}

// Declares the enumerators of `d` in the current scope and picks its integer type, as
// gcc does: `unsigned int`, or `int` when a value is negative, or the 64-bit type of
// that signedness when one does not fit. A `packed` enum takes the smallest type that
// holds its values instead. Enumerators are `int`, unless a value of the
// enum does not fit in one; then they all have the enum's type.
static void define_enum(TypeChecker *tc, const AstDecl *d) {
    AstEnum *e = d->enum_def;
    long long value = -1;
    bool is_huge = false;       // `value` holds the bits of a number above LLONG_MAX
    bool any_huge = false, any_negative = false, all_int = true, all_uint = true;
    long long lowest = 0, highest = 0;
    for (int i = 0; i < e->count; i++) {
        const AstEnumerator *item = &e->items[i];
        if (item->value) {
            HirType *vty = NULL;
            if (!eval_int_constant_type(tc, item->value, "enumerator value", &value, &vty)) value = 0;
            is_huge = value < 0 && vty && vty->is_unsigned;
        } else {
            if (is_huge && value == -1) {
                diag_emit(tc->diag, DIAG_ERROR, item->span, "enumerator value is too large",
                          "does not fit in `unsigned long`");
            }
            if (value == INT64_MAX) is_huge = true;
            value = (long long)((unsigned long long)value + 1);
        }
        bool fits_int = !is_huge && value >= INT32_MIN && value <= INT32_MAX;
        bool fits_uint = !is_huge && value >= 0 && value <= UINT32_MAX;
        any_huge = any_huge || is_huge;
        any_negative = any_negative || (value < 0 && !is_huge);
        all_int = all_int && fits_int;
        all_uint = all_uint && fits_uint;
        if (!is_huge && value < lowest) lowest = value;
        if (!is_huge && value > highest) highest = value;

        if (lookup_in_current_scope(tc, item->name)) {
            char msg[160];
            snprintf(msg, sizeof(msg), "`%s` is already defined in this scope", item->name);
            diag_emit(tc->diag, DIAG_ERROR, item->span, msg, "redefined here");
            continue;
        }
        insert_symbol(tc, (Symbol){
            .name = item->name,
            .kind = SYM_ENUMERATOR,
            .type = fits_int ? tc->ty_int : fits_uint ? tc->ty_uint : is_huge ? tc->ty_ulong : tc->ty_long,
            .enum_val = value,
            .span = item->span
        });
    }
    if (any_huge && any_negative) {
        diag_emit(tc->diag, DIAG_ERROR, d->span, "no integer type can hold every value of this enum",
                  "has both negative values and values above `LONG_MAX`");
    }
    e->resolved = any_negative ? (all_int ? tc->ty_int : tc->ty_long)
                               : (all_uint ? tc->ty_uint : tc->ty_ulong);
    static const HirTypeKind narrow[] = { HIR_TY_CHAR, HIR_TY_SHORT };
    for (int i = 0; e->is_packed && !any_huge && i < 2; i++) {
        long long top = any_negative ? (i ? INT16_MAX : INT8_MAX) : (i ? UINT16_MAX : UINT8_MAX);
        if (highest > top || lowest < (i ? INT16_MIN : INT8_MIN)) continue;
        e->resolved = int_type_of(tc, narrow[i], !any_negative);
        break;
    }
    for (int i = 0; !all_int && i < e->count; i++) {
        Symbol *sym = lookup_in_current_scope(tc, e->items[i].name);
        if (sym && sym->kind == SYM_ENUMERATOR) sym->type = e->resolved;
    }
}

// `_Static_assert(cond, "message")`: an error, with the message, if `cond` is 0
static void check_static_assert(TypeChecker *tc, const AstDecl *d) {
    long long value = 0;
    if (!eval_int_constant(tc, d->static_assert_decl.cond, "`_Static_assert` condition", &value) || value) return;
    const AstExpr *m = d->static_assert_decl.message;
    char msg[320];
    if (m) snprintf(msg, sizeof(msg), "static assertion failed: \"%.*s\"", m->str_len > 256 ? 256 : (int)m->str_len, m->str_val);
    else snprintf(msg, sizeof(msg), "static assertion failed");
    diag_emit(tc->diag, DIAG_ERROR, d->static_assert_decl.cond->span, msg, "this is 0");
}

static void define_tag(TypeChecker *tc, const AstDecl *d) {
    if (d->kind == DECL_STATIC_ASSERT) check_static_assert(tc, d);
    else if (d->kind == DECL_ENUM) define_enum(tc, d);
    else define_struct(tc, d);
}

// A `typedef` at file scope, in the first pass
static void declare_file_typedef(TypeChecker *tc, const AstDecl *d) {
    HirType *target = resolve_typedef(tc, d->type_def.target, d->type_def.attrs, false, d->span);
    if (d->type_def.is_transparent) make_transparent(tc, target, d->span);
    // C11 allows repeating a typedef with the same type, which headers do
    HirType *earlier = find_typedef(tc, d->name);
    if (earlier) {
        if (!types_equal(earlier, target)) {
            char msg[160];
            snprintf(msg, sizeof(msg), "typedef `%s` is redefined with a different type", d->name);
            diag_emit(tc->diag, DIAG_ERROR, d->span, msg, "conflicts with an earlier typedef");
        }
        return;
    }
    ARENA_VEC_PUSH(tc->arena, tc->typedefs, TypedefEntry) = (TypedefEntry){
        d->name, target, d->type_def.target, d->type_def.attrs, is_incomplete(target), d->span
    };
}

HirModule *typeck_lower_ast(const AstTranslationUnit *tu, Arena *hir_arena,
                            StringInterner *interner, DiagEngine *diag) {
    TypeChecker tc;
    memset(&tc, 0, sizeof(TypeChecker));
    tc.arena = hir_arena;
    tc.interner = interner;
    tc.diag = diag;

    tc.ty_error  = make_primitive_type(hir_arena, HIR_TY_ERROR,  0, 1);
    tc.ty_void   = make_primitive_type(hir_arena, HIR_TY_VOID,   0, 1);
    tc.ty_bool   = make_int_type(hir_arena, HIR_TY_BOOL,  1, true);
    tc.ty_char   = make_int_type(hir_arena, HIR_TY_CHAR,  1, false);
    tc.ty_uchar  = make_int_type(hir_arena, HIR_TY_CHAR,  1, true);
    tc.ty_short  = make_int_type(hir_arena, HIR_TY_SHORT, 2, false);
    tc.ty_ushort = make_int_type(hir_arena, HIR_TY_SHORT, 2, true);
    tc.ty_int    = make_int_type(hir_arena, HIR_TY_INT,   4, false);
    tc.ty_uint   = make_int_type(hir_arena, HIR_TY_INT,   4, true);
    tc.ty_long   = make_int_type(hir_arena, HIR_TY_LONG,  8, false);
    tc.ty_ulong  = make_int_type(hir_arena, HIR_TY_LONG,  8, true);
    tc.ty_schar  = make_int_type(hir_arena, HIR_TY_CHAR,  1, false);
    tc.ty_llong  = make_int_type(hir_arena, HIR_TY_LONG,  8, false);
    tc.ty_ullong = make_int_type(hir_arena, HIR_TY_LONG,  8, true);
    tc.ty_schar->is_twin = tc.ty_llong->is_twin = tc.ty_ullong->is_twin = true;
    tc.ty_float  = make_primitive_type(hir_arena, HIR_TY_FLOAT,  4, 4);
    tc.ty_double = make_primitive_type(hir_arena, HIR_TY_DOUBLE, 8, 8);
    tc.ty_long_double = make_primitive_type(hir_arena, HIR_TY_LONG_DOUBLE, 16, 16);
    tc.ty_float128 = make_primitive_type(hir_arena, HIR_TY_FLOAT128, 16, 16);
    for (int u = 0; u < 2; u++) {
        tc.ty_int128[u] = make_primitive_type(hir_arena, HIR_TY_INT128, 16, 16);
        tc.ty_int128[u]->is_unsigned = u;
    }

    // Built-in `typedef struct __va_list_tag { ... } va_list[1];` with the System V layout,
    // so a `va_list` can be handed to libc's `vprintf` family
    {
        HirStructDef *tag = ARENA_NEW(hir_arena, HirStructDef);
        tag->name = intern_cstr(interner, "__va_list_tag");
        HirType *void_ptr = make_pointer_type(hir_arena, tc.ty_void, false);
        tag->field_count = 4;
        tag->fields = ARENA_ARRAY(hir_arena, HirField, 4);
        tag->fields[0] = (HirField){ .name = intern_cstr(interner, "gp_offset"), .type = tc.ty_int, .offset = 0 };
        tag->fields[1] = (HirField){ .name = intern_cstr(interner, "fp_offset"), .type = tc.ty_int, .offset = 4 };
        tag->fields[2] = (HirField){ .name = intern_cstr(interner, "overflow_arg_area"), .type = void_ptr, .offset = 8 };
        tag->fields[3] = (HirField){ .name = intern_cstr(interner, "reg_save_area"), .type = void_ptr, .offset = 16 };
        tag->size = 24;
        tag->align = 8;
        tag->is_complete = true;
        tc.va_tag = tag;

        HirType *tag_ty = ARENA_NEW(hir_arena, HirType);
        tag_ty->kind = HIR_TY_STRUCT;
        tag_ty->size = 24;
        tag_ty->align = 8;
        tag_ty->struct_def = tag;
        HirType *va_list_ty = make_array_type(hir_arena, tag_ty, 1);
        ARENA_VEC_PUSH(hir_arena, tc.typedefs, TypedefEntry) = (TypedefEntry){
            .alias = intern_cstr(interner, "va_list"),
            .target = va_list_ty
        };
        // gcc's name for it, which <stdarg.h> and <stdio.h> use
        ARENA_VEC_PUSH(hir_arena, tc.typedefs, TypedefEntry) = (TypedefEntry){
            .alias = intern_cstr(interner, "__builtin_va_list"),
            .target = va_list_ty
        };
    }
    // gcc's names for `__int128`
    ARENA_VEC_PUSH(hir_arena, tc.typedefs, TypedefEntry) = (TypedefEntry){
        .alias = intern_cstr(interner, "__int128_t"), .target = tc.ty_int128[0]
    };
    ARENA_VEC_PUSH(hir_arena, tc.typedefs, TypedefEntry) = (TypedefEntry){
        .alias = intern_cstr(interner, "__uint128_t"), .target = tc.ty_int128[1]
    };


    push_scope(&tc); // Global scope

    tc.early_unit = tu;

    // Pass 1: In declaration order, register struct tags (laying each out) and typedefs
    for (int i = 0; i < tu->decl_count; i++) {
        const AstDecl *d = tu->decls[i];
        tc.early_count = i;
        if (d->kind == DECL_STRUCT || d->kind == DECL_ENUM) {
            define_tag(&tc, d);
        } else if (d->kind == DECL_TYPEDEF) {
            declare_file_typedef(&tc, d);
        }
    }

    // Pass 2: Register all function signatures in global scope
    HirFunction **funcs = ARENA_ARRAY(hir_arena, HirFunction *, (size_t)(tu->decl_count > 0 ? tu->decl_count : 1));
    int fn_count = 0;

    for (int i = 0; i < tu->decl_count; i++) {
        const AstDecl *d = tu->decls[i];
        tc.early_count = i;
        if (declares_function(&tc, d)) funcs[fn_count++] = declare_function(&tc, d);
    }

    tc.early_unit = NULL;
    resolve_function_aliases(&tc);

    // Pass 3: In declaration order, define global variables (each visible only to what
    // follows it, as in C), and type-check function bodies, lowering them to HIR
    int fn_idx = 0;
    for (int i = 0; i < tu->decl_count; i++) {
        const AstDecl *d = tu->decls[i];
        if (d->kind == DECL_STATIC_ASSERT) {   // Here, so that it can use the globals before it
            check_static_assert(&tc, d);
            continue;
        }
        if (d->kind == DECL_VAR && !declares_function(&tc, d)) {
            check_global(&tc, d);
            continue;
        }
        if (d->kind != DECL_FUNCTION && d->kind != DECL_VAR) continue;

        HirFunction *fn = funcs[fn_idx++];
        if (d->kind == DECL_VAR) {
            if (d->var.init) {
                diag_emit(diag, DIAG_ERROR, d->span, "a function cannot be initialized like a variable",
                          "declare a pointer to one instead");
            }
            continue;
        }
        if (!d->func.body) continue;
        check_definition_signature(&tc, d, fn);

        tc.current_func = fn;
        tc.next_local_id = (uint32_t)fn->param_count;

        push_scope(&tc);
        for (int p = 0; p < fn->param_count; p++) {
            insert_symbol(&tc, (Symbol){
                .name = fn->params[p].name,
                .kind = SYM_VAR,
                .type = fn->params[p].type,
                .local_id = fn->params[p].local_id,
                .span = d->func.type->func.params[p].span
            });
        }

        tc.labels.len = 0;
        tc.computed_goto_span = (Span){0};
        fn->body = check_stmt(&tc, d->func.body);
        const Label *labels = tc.labels.data;
        fn->label_addrs = ARENA_ARRAY(hir_arena, InternedStr, tc.labels.len + 1);
        fn->label_syms = ARENA_ARRAY(hir_arena, InternedStr, tc.labels.len + 1);
        for (size_t l = 0; l < tc.labels.len; l++) {
            if (labels[l].symbol) {
                fn->label_addrs[fn->label_addr_count] = labels[l].name;
                fn->label_syms[fn->label_addr_count++] = labels[l].symbol;
            }
            if (labels[l].is_defined) continue;
            char msg[160];
            snprintf(msg, sizeof(msg), "there is no label `%s` in this function", labels[l].name);
            diag_emit(diag, DIAG_ERROR, labels[l].span, msg, "unknown label");
        }
        if (tc.computed_goto_span.line && fn->label_addr_count == 0) {
            diag_emit(diag, DIAG_ERROR, tc.computed_goto_span, "`goto *` needs a label whose address `&&label` takes",
                      "there is none in this function");
        }
        fn->local_count = tc.next_local_id;
        pop_scope(&tc);
        tc.current_func = NULL;
    }

    check_symbol_attributes(&tc, funcs, fn_count);
    pop_scope(&tc);

    HirModule *mod = ARENA_NEW(hir_arena, HirModule);
    mod->structs = tc.structs.data;
    mod->struct_count = (int)tc.structs.len;
    mod->aliases = tc.hir_aliases.data;
    mod->alias_count = (int)tc.hir_aliases.len;
    mod->functions = funcs;
    mod->function_count = fn_count;
    mod->globals = tc.globals.data;
    mod->global_count = (int)tc.globals.len;
    return mod;
}

// ============================================================================
// 7. HIR PRETTY-PRINTER
// ============================================================================

static void hir_print_expr(const HirExpr *e) {
    char ty_buf[128];
    format_type_name(e->type, ty_buf, sizeof(ty_buf));

    switch (e->kind) {
        case HIR_EXPR_INT_LIT:    printf("%lld: %s", e->int_val, ty_buf); break;
        case HIR_EXPR_FLOAT_LIT:
            if (is_long_double(e->type)) printf("%Lg: %s", ld_value(e->ld_val), ty_buf);
            else printf("%g: %s", e->float_val, ty_buf);
            break;
        case HIR_EXPR_STRING_LIT: printf("\"%s\": %s", e->str_val, ty_buf); break;
        case HIR_EXPR_VAR:
            if (e->var.is_global) printf("global %s: %s", e->var.name, ty_buf);
            else printf("%s#%u: %s", e->var.name, e->var.local_id, ty_buf);
            break;
        case HIR_EXPR_FUNC:       printf("fn %s: %s", e->var.name, ty_buf); break;
        case HIR_EXPR_LABEL_ADDR: printf("&&%s: %s", e->var.name, ty_buf); break;
        case HIR_EXPR_ADDR_OF:
            printf("(&"); hir_print_expr(e->unary.operand); printf("): %s", ty_buf); break;
        case HIR_EXPR_DEREF:
            printf("(*"); hir_print_expr(e->unary.operand); printf("): %s", ty_buf); break;
        case HIR_EXPR_UNARY:
            printf("(%.*s", e->span.length, e->span.start); hir_print_expr(e->unary.operand); printf("): %s", ty_buf); break;
        case HIR_EXPR_CONDITIONAL:
            printf("("); hir_print_expr(e->conditional.cond);
            printf(" ? "); hir_print_expr(e->conditional.then_expr);
            printf(" : "); hir_print_expr(e->conditional.else_expr);
            printf("): %s", ty_buf); break;
        case HIR_EXPR_COMPLEX:
            printf("("); hir_print_expr(e->binary.lhs);
            printf(" + i * "); hir_print_expr(e->binary.rhs); printf("): %s", ty_buf); break;
        case HIR_EXPR_COMMA:
        case HIR_EXPR_BINARY:
            printf("("); hir_print_expr(e->binary.lhs);
            printf(" %.*s ", e->span.length, e->span.start);
            hir_print_expr(e->binary.rhs); printf("): %s", ty_buf); break;
        case HIR_EXPR_ASSIGN:
            printf("("); hir_print_expr(e->assign.target);
            printf(" %.*s ", e->span.length, e->span.start);
            hir_print_expr(e->assign.value); printf("): %s", ty_buf); break;
        case HIR_EXPR_CAST:
            printf("(%s)", ty_buf); hir_print_expr(e->unary.operand); break;
        case HIR_EXPR_COMPOUND:
            printf("compound#%u: %s", e->compound->local_decl.local_id, ty_buf); break;
        case HIR_EXPR_STMT:
            printf("({ %d statement(s); ", e->block.body->block.stmt_count);
            if (e->block.value) hir_print_expr(e->block.value);
            printf(" }): %s", ty_buf); break;
        case HIR_EXPR_VA_START:
            printf("va_start("); hir_print_expr(e->unary.operand); printf(")"); break;
        case HIR_EXPR_VA_ARG:
            printf("va_arg("); hir_print_expr(e->unary.operand); printf("): %s", ty_buf); break;
        case HIR_EXPR_VA_END:
            printf("va_end("); hir_print_expr(e->unary.operand); printf(")"); break;
        case HIR_EXPR_VA_COPY:
            printf("va_copy("); hir_print_expr(e->binary.lhs); printf(", ");
            hir_print_expr(e->binary.rhs); printf(")"); break;
        case HIR_EXPR_FIELD:
            printf("("); hir_print_expr(e->field.base);
            printf(".%s [offset +%zu]): %s", e->field.field->name ? e->field.field->name : "(anonymous)", e->field.field->offset, ty_buf); break;
        case HIR_EXPR_CALL:
            if (e->call.callee) { printf("("); hir_print_expr(e->call.callee); printf(")("); }
            else printf("%s(", e->call.func_name);
            for (int i = 0; i < e->call.arg_count; i++) {
                if (i > 0) printf(", ");
                hir_print_expr(e->call.args[i]);
            }
            printf("): %s", ty_buf);
            break;
    }
}

static void hir_print_stmt(const HirStmt *s, int depth) {
    if (!s) return;
    for (int i = 0; i < depth; i++) printf("  ");

    switch (s->kind) {
        case HIR_STMT_BLOCK:
            printf("HirBlock {\n");
            for (int i = 0; i < s->block.stmt_count; i++) hir_print_stmt(s->block.stmts[i], depth + 1);
            for (int i = 0; i < depth; i++) printf("  ");
            printf("}\n");
            break;
        case HIR_STMT_LOCAL_DECL: {
            char ty_buf[128];
            format_type_name(s->local_decl.type, ty_buf, sizeof(ty_buf));
            printf("LocalDecl %s#%u: %s", s->local_decl.name, s->local_decl.local_id, ty_buf);
            if (s->local_decl.init) { printf(" = "); hir_print_expr(s->local_decl.init); }
            if (s->local_decl.has_init_list) {
                printf(" = {");
                for (int i = 0; i < s->local_decl.item_count; i++) {
                    printf("%s[+%zu] ", i > 0 ? ", " : "", s->local_decl.items[i].offset);
                    hir_print_expr(s->local_decl.items[i].value);
                }
                printf("}");
            }
            printf("\n");
            break;
        }
        case HIR_STMT_IF:
            printf("HirIf ("); hir_print_expr(s->if_stmt.cond); printf(")\n");
            hir_print_stmt(s->if_stmt.then_branch, depth + 1);
            if (s->if_stmt.else_branch) {
                for (int i = 0; i < depth; i++) printf("  ");
                printf("Else\n");
                hir_print_stmt(s->if_stmt.else_branch, depth + 1);
            }
            break;
        case HIR_STMT_WHILE:
            printf(s->while_stmt.is_do ? "HirDoWhile (" : "HirWhile ("); hir_print_expr(s->while_stmt.cond); printf(")\n");
            hir_print_stmt(s->while_stmt.body, depth + 1);
            break;
        case HIR_STMT_SWITCH:
            printf("HirSwitch ("); hir_print_expr(s->switch_stmt.cond); printf(") {\n");
            for (int c = 0; c < s->switch_stmt.case_count; c++) {
                for (int i = 0; i < depth + 1; i++) printf("  ");
                if (s->switch_stmt.cases[c].is_unlabeled) printf("(before any label):\n");
                else if (s->switch_stmt.cases[c].is_default) printf("default:\n");
                else printf("case %lld:\n", s->switch_stmt.cases[c].case_val);
                for (int j = 0; j < s->switch_stmt.cases[c].stmt_count; j++) {
                    hir_print_stmt(s->switch_stmt.cases[c].stmts[j], depth + 2);
                }
            }
            for (int i = 0; i < depth; i++) printf("  ");
            printf("}\n");
            break;
        case HIR_STMT_BREAK:
            printf("HirBreak\n");
            break;
        case HIR_STMT_GOTO:
            printf("HirGoto %s\n", s->jump.label ? s->jump.label : "*");
            break;
        case HIR_STMT_LABEL:
            printf("HirLabel %s\n", s->jump.label);
            if (s->jump.body) hir_print_stmt(s->jump.body, depth);
            break;
        case HIR_STMT_CONTINUE:
            printf("HirContinue\n");
            break;
        case HIR_STMT_RETURN:
            printf("HirReturn");
            if (s->return_stmt.value) { printf(" "); hir_print_expr(s->return_stmt.value); }
            printf("\n");
            break;
        case HIR_STMT_EXPR:
            printf("HirExpr: "); hir_print_expr(s->expr_stmt.expr); printf("\n");
            break;
    }
}

void hir_print(const HirModule *mod) {
    for (int i = 0; i < mod->struct_count; i++) {
        const HirStructDef *s = mod->structs[i];
        const char *kw = s->is_union ? "union" : "struct";
        if (!s->is_complete) {
            printf("HirStruct `%s %s` (incomplete)\n\n", kw, s->name);
            continue;
        }
        printf("HirStruct `%s %s` (size = %zu bytes, align = %zu bytes) {\n",
               kw, s->name, s->size, s->align);
        for (int f = 0; f < s->field_count; f++) {
            const HirField *fd = &s->fields[f];
            char ty_buf[160];
            format_type_name(fd->type, ty_buf, sizeof(ty_buf));
            if (fd->bit_width) {
                printf("  +%02zu: %s %s : %d (bits %d..%d)\n", fd->offset, ty_buf, fd->name,
                       fd->bit_width, fd->bit_offset, fd->bit_offset + fd->bit_width - 1);
            } else {
                printf("  +%02zu: %s %s (size %zu)\n", fd->offset, ty_buf, fd->name ? fd->name : "(anonymous)", fd->type->size);
            }
        }
        printf("}\n\n");
    }
    for (int i = 0; i < mod->global_count; i++) {
        const HirGlobal *g = &mod->globals[i];
        char ty_buf[160];
        format_type_name(g->type, ty_buf, sizeof(ty_buf));
        printf("HirGlobal `%s`: %s%s%s (size = %zu bytes) = ", g->link_name, g->is_static ? "static " : "",
               g->is_extern ? "extern " : "", ty_buf, g->type->size);
        if (g->init_count == 0) printf(g->is_extern ? "(defined elsewhere)" : "zero");
        for (int k = 0; k < g->init_count; k++) {
            const HirConstInit *c = &g->inits[k];
            if (k > 0) printf(", ");
            if (g->type->kind == HIR_TY_ARRAY || g->type->kind == HIR_TY_STRUCT) printf("[+%zu] ", c->offset);
            switch (c->kind) {
                case HIR_INIT_INT:    printf("%lld", c->int_val); break;
                case HIR_INIT_FLOAT:
                    if (is_long_double(c->type)) printf("%Lg", ld_value(c->ld_val));
                    else printf("%g", c->float_val);
                    break;
                case HIR_INIT_STRING:
                case HIR_INIT_CHARS:  printf("\"%s\"", c->str_val); break;
                case HIR_INIT_ADDR:
                    printf("&%s", c->str_val);
                    if (c->int_val) printf("%+lld", c->int_val);
                    break;
            }
        }
        printf("\n");
    }
    if (mod->global_count > 0) printf("\n");

    for (int i = 0; i < mod->function_count; i++) {
        const HirFunction *fn = mod->functions[i];
        char rbuf[160];
        format_type_name(fn->return_type, rbuf, sizeof(rbuf));
        printf("HirFunc `%s`", fn->name);
        if (fn->link_name != fn->name) printf(" (symbol `%s`)", fn->link_name);
        printf("%s (locals = %u) -> %s\n", fn->is_static ? " static" : "", fn->local_count, rbuf);
        if (fn->body) hir_print_stmt(fn->body, 1);
        printf("\n");
    }
}
