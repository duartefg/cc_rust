// The C preprocessor: directives, conditional inclusion, `#include` search and macro
// expansion (C11 6.10). Tokens come from a stack of open files and, ahead of them, a
// queue of tokens produced by macro expansion; `pp_next_token` hands fully expanded
// tokens to the parser.
//
// Macro expansion follows Prosser's algorithm: each token carries the set of macro names
// that produced it (its hideset), and a macro is not expanded again inside a token that
// it produced. This is what stops `#define x x + 1` from recursing.
#include "pp.h"
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

// Stands for the compiler's own headers in the include search list
static const char BUILTIN_DIR[] = "<built-in>";

// Expanded tokens waiting to be read; more means a macro grew out of control
#define PP_MAX_QUEUED_TOKENS (16 * 1024 * 1024)

// Defined before the program is read: what the target and the language look like to
// the program. Like clang, cc_rust claims to be GCC 4.2.1 (`__GNUC__`), the version whose
// extensions system headers and programs most often need: those it supports (attributes,
// built-ins, statement expressions, labels as values, ...).
static const char PREDEFINED[] =
    "#define __GNUC__ 4\n"
    "#define __GNUC_MINOR__ 2\n"
    "#define __GNUC_PATCHLEVEL__ 1\n"
    "#define __STDC__ 1\n"
    "#define __STDC_VERSION__ 201112L\n"
    "#define __STDC_HOSTED__ 1\n"
    "#define __STDC_NO_ATOMICS__ 1\n"
    "#define __STDC_NO_THREADS__ 1\n"
    "#define __STDC_NO_VLA__ 1\n"
    "#define __CC_RUST__ 1\n"
    "#define __x86_64__ 1\n"
    "#define __x86_64 1\n"
    "#define __amd64__ 1\n"
    "#define __amd64 1\n"
    "#define __linux__ 1\n"
    "#define __linux 1\n"
    "#define __gnu_linux__ 1\n"
    "#define __unix__ 1\n"
    "#define __unix 1\n"
    "#define __ELF__ 1\n"
    "#define __LP64__ 1\n"
    "#define _LP64 1\n"
    "#define __CHAR_BIT__ 8\n"
    "#define __SIZEOF_SHORT__ 2\n"
    "#define __SIZEOF_INT__ 4\n"
    "#define __SIZEOF_LONG__ 8\n"
    "#define __SIZEOF_LONG_LONG__ 8\n"
    "#define __SIZEOF_POINTER__ 8\n"
    "#define __ATOMIC_RELAXED 0\n"
    "#define __ATOMIC_CONSUME 1\n"
    "#define __ATOMIC_ACQUIRE 2\n"
    "#define __ATOMIC_RELEASE 3\n"
    "#define __ATOMIC_ACQ_REL 4\n"
    "#define __ATOMIC_SEQ_CST 5\n"
    "#define __GCC_ATOMIC_BOOL_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_CHAR_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_CHAR16_T_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_CHAR32_T_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_WCHAR_T_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_SHORT_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_INT_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_LONG_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_LLONG_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_POINTER_LOCK_FREE 2\n"
    "#define __GCC_ATOMIC_TEST_AND_SET_TRUEVAL 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_1 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_2 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4 1\n"
    "#define __GCC_HAVE_SYNC_COMPARE_AND_SWAP_8 1\n"
    "#define __SIZEOF_FLOAT__ 4\n"
    "#define __SIZEOF_DOUBLE__ 8\n"
    "#define __SIZEOF_LONG_DOUBLE__ 16\n"
    "#define __SIZEOF_SIZE_T__ 8\n"
    "#define __SIZEOF_PTRDIFF_T__ 8\n"
    "#define __SIZEOF_WCHAR_T__ 4\n"
    "#define __SIZEOF_WINT_T__ 4\n"
    "#define __SIZE_TYPE__ unsigned long\n"
    "#define __PTRDIFF_TYPE__ long\n"
    "#define __WCHAR_TYPE__ int\n"
    "#define __WINT_TYPE__ unsigned int\n"
    "#define __INTMAX_TYPE__ long\n"
    "#define __UINTMAX_TYPE__ unsigned long\n"
    "#define __INTPTR_TYPE__ long\n"
    "#define __UINTPTR_TYPE__ unsigned long\n"
    "#define __SCHAR_MAX__ 0x7f\n"
    "#define __SHRT_MAX__ 0x7fff\n"
    "#define __INT_MAX__ 0x7fffffff\n"
    "#define __LONG_MAX__ 0x7fffffffffffffffL\n"
    "#define __LONG_LONG_MAX__ 0x7fffffffffffffffLL\n"
    "#define __WCHAR_MAX__ 0x7fffffff\n"
    "#define __WCHAR_MIN__ (-__WCHAR_MAX__ - 1)\n"
    "#define __SIZE_MAX__ 0xffffffffffffffffUL\n"
    "#define __PTRDIFF_MAX__ 0x7fffffffffffffffL\n"
    "#define __INTMAX_MAX__ 0x7fffffffffffffffL\n"
    "#define __UINTMAX_MAX__ 0xffffffffffffffffUL\n"
    "#define __ORDER_LITTLE_ENDIAN__ 1234\n"
    "#define __ORDER_BIG_ENDIAN__ 4321\n"
    "#define __ORDER_PDP_ENDIAN__ 3412\n"
    "#define __BYTE_ORDER__ __ORDER_LITTLE_ENDIAN__\n"
    "#define __USER_LABEL_PREFIX__\n"
    "#define __REGISTER_PREFIX__\n";

// ============================================================================
// 1. Helpers
// ============================================================================

__attribute__((format(printf, 2, 3), nonnull(2)))
static const char *pp_format(Preprocessor *pp, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    char probe[1];
    int n = vsnprintf(probe, sizeof(probe), format, ap);
    va_end(ap);
    char *buf = arena_alloc_aligned(pp->arena, (size_t)n + 1, 1);
    va_start(ap, format);
    vsnprintf(buf, (size_t)n + 1, format, ap);
    va_end(ap);
    return buf;
}

static void pp_error(Preprocessor *pp, Span span, const char *message, const char *label) {
    if (pp->diag) diag_emit(pp->diag, DIAG_ERROR, span, message, label);
}

static void pp_warning(Preprocessor *pp, Span span, const char *message, const char *label) {
    if (pp->diag) diag_emit(pp->diag, DIAG_WARNING, span, message, label);
}

static InternedStr tok_name(Preprocessor *pp, Token t) {
    return intern_slice(pp->interner, t.start, (size_t)t.length);
}

// Identifiers and keywords: both can name macros and parameters
static bool is_ident_like(Token t) {
    return t.type == TOKEN_IDENTIFIER || (t.type >= TOKEN_AUTO && t.type <= TOKEN_WHILE);
}

static bool tok_is(Token t, const char *text) {
    size_t n = strlen(text);
    return (size_t)t.length == n && memcmp(t.start, text, n) == 0;
}

static Token eof_token(void) {
    return (Token){ TOKEN_EOF, "", 0, { "<eof>", NULL, 0, 0, NULL, NULL, 0, 0 }, true, false };
}

// A token with new text (a pasted or stringized token, a number, ...), placed at `like`
static Token token_with_text(Preprocessor *pp, Token like, TokenType type, const char *text) {
    size_t n = strlen(text);
    char *copy = arena_alloc_aligned(pp->arena, n + 1, 1);
    memcpy(copy, text, n + 1);
    Token t = like;
    t.type = type;
    t.start = copy;
    t.length = (int)n;
    return t;
}

static char *read_file_into_arena(Arena *arena, const char *path) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (size < 0) {
        fclose(f);
        return NULL;
    }

    char *buf = arena_alloc_aligned(arena, (size_t)size + 1, 1);
    size_t read_bytes = fread(buf, 1, (size_t)size, f);
    buf[read_bytes] = '\0';
    lexer_join_lines(buf);
    fclose(f);
    return buf;
}

// ============================================================================
// 2. Hidesets
// ============================================================================

static bool hs_contains(const Hideset *hs, InternedStr name) {
    for (; hs; hs = hs->next) {
        if (hs->name == name) return true;
    }
    return false;
}

static Hideset *hs_add(Preprocessor *pp, Hideset *hs, InternedStr name) {
    if (hs_contains(hs, name)) return hs;
    Hideset *node = ARENA_NEW(pp->arena, Hideset);
    node->name = name;
    node->next = hs;
    node->len = (hs ? hs->len : 0) + 1;
    return node;
}

static Hideset *hs_union(Preprocessor *pp, Hideset *a, Hideset *b) {
    if (!a) return b;
    if (!b) return a;
    Hideset *result = b;
    for (; a; a = a->next) result = hs_add(pp, result, a->name);
    return result;
}

static Hideset *hs_intersect(Preprocessor *pp, const Hideset *a, const Hideset *b) {
    Hideset *result = NULL;
    for (; a; a = a->next) {
        if (hs_contains(b, a->name)) result = hs_add(pp, result, a->name);
    }
    return result;
}

// ============================================================================
// 3. Macro table
// ============================================================================

static size_t hash_ptr(const void *p) {
    uint64_t x = (uint64_t)(uintptr_t)p;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return (size_t)x;
}

static MacroSlot *macro_slot(Preprocessor *pp, InternedStr name, bool insert) {
    if (insert && (pp->macro_count + 1) * 2 > pp->macro_cap) {
        size_t old_cap = pp->macro_cap;
        MacroSlot *old = pp->macros;
        pp->macro_cap = old_cap ? old_cap * 2 : 1024;
        pp->macros = ARENA_ARRAY(pp->arena, MacroSlot, pp->macro_cap);
        for (size_t i = 0; i < old_cap; i++) {
            if (!old[i].name) continue;
            size_t j = hash_ptr(old[i].name) & (pp->macro_cap - 1);
            while (pp->macros[j].name) j = (j + 1) & (pp->macro_cap - 1);
            pp->macros[j] = old[i];
        }
    }
    if (pp->macro_cap == 0) return NULL;
    size_t mask = pp->macro_cap - 1;
    size_t i = hash_ptr(name) & mask;
    while (pp->macros[i].name && pp->macros[i].name != name) i = (i + 1) & mask;
    if (pp->macros[i].name == name) return &pp->macros[i];
    if (!insert) return NULL;
    pp->macros[i].name = name;
    pp->macro_count++;
    return &pp->macros[i];
}

static Macro *find_macro(Preprocessor *pp, InternedStr name) {
    MacroSlot *slot = macro_slot(pp, name, false);
    return slot ? slot->macro : NULL;
}

static void define_builtin(Preprocessor *pp, const char *name, MacroKind kind) {
    Macro *m = ARENA_NEW(pp->arena, Macro);
    m->name = intern_cstr(pp->interner, name);
    m->kind = kind;
    m->is_defined = true;
    macro_slot(pp, m->name, true)->macro = m;
}

// Same parameters and the same body, spelled and spaced alike (C11 6.10.3p2)
static bool macros_identical(const Macro *a, const Macro *b) {
    if (a->kind != b->kind || a->is_function_like != b->is_function_like ||
        a->is_variadic != b->is_variadic || a->param_count != b->param_count ||
        a->body_count != b->body_count) {
        return false;
    }
    for (int i = 0; i < a->param_count; i++) {
        if (a->params[i] != b->params[i]) return false;
    }
    for (int i = 0; i < a->body_count; i++) {
        Token x = a->body[i], y = b->body[i];
        if (x.length != y.length || memcmp(x.start, y.start, (size_t)x.length) != 0) return false;
        if (i > 0 && x.has_space != y.has_space) return false;
    }
    return true;
}

// ============================================================================
// 4. Files and the token queue
// ============================================================================

static void push_file(Preprocessor *pp, InternedStr path, const char *source,
                      int search_index, bool is_system, Span call_site) {
    if (pp->diag) diag_register_source(pp->diag, path, source);
    PPFile *f = &pp->files[++pp->file_top];
    memset(f, 0, sizeof(PPFile));
    lexer_init(&f->lexer, path, source);
    f->path = path;
    const char *slash = strrchr(path, '/');
    f->dir = slash ? intern_slice(pp->interner, path, (size_t)(slash - path + 1)) : "";
    f->search_index = search_index;
    f->is_system = is_system;
    f->call_site = call_site;
    f->cond_base = pp->cond_top;
}

static void push_token(Preprocessor *pp, PPToken t) {
    ARENA_VEC_PUSH(pp->arena, pp->queue, PPToken) = t;
}

// Puts `toks` ahead of everything else, in order
static void push_tokens(Preprocessor *pp, const PPToken *toks, size_t n) {
    for (size_t i = n; i-- > 0;) push_token(pp, toks[i]);
}

static bool is_skipping(const Preprocessor *pp) {
    return pp->cond_top >= 0 && !pp->cond_stack[pp->cond_top].active;
}

static void cond_push(Preprocessor *pp, CondFrame frame) {
    if (pp->cond_top + 1 == pp->cond_cap) {
        int cap = pp->cond_cap ? pp->cond_cap * 2 : 16;
        CondFrame *grown = ARENA_ARRAY(pp->arena, CondFrame, (size_t)cap);
        if (pp->cond_top >= 0) {
            memcpy(grown, pp->cond_stack, sizeof(CondFrame) * (size_t)(pp->cond_top + 1));
        }
        pp->cond_stack = grown;
        pp->cond_cap = cap;
    }
    pp->cond_stack[++pp->cond_top] = frame;
}

static void close_file(Preprocessor *pp) {
    PPFile *f = &pp->files[pp->file_top];
    while (pp->cond_top > f->cond_base) {
        pp_error(pp, pp->cond_stack[pp->cond_top].span,
                 "unterminated conditional directive", "this `#if` has no `#endif`");
        pp->cond_top--;
    }
    pp->file_top--;
}

// ============================================================================
// 5. Reading directive lines
// ============================================================================

static Lexer *cur_lexer(Preprocessor *pp) {
    return &pp->files[pp->file_top].lexer;
}

// True when the rest of the directive line is empty
static bool at_line_end(Preprocessor *pp) {
    Lexer *lex = cur_lexer(pp);
    lexer_skip_whitespace(lex);
    return lex->at_bol || *lex->current == '\0';
}

static void skip_line(Preprocessor *pp) {
    while (!at_line_end(pp)) lexer_next_token(cur_lexer(pp));
}

// The rest of the directive line as tokens
static PPToken *read_line(Preprocessor *pp, size_t *count) {
    ArenaVec v = {0};
    while (!at_line_end(pp)) {
        ARENA_VEC_PUSH(pp->arena, v, PPToken) = (PPToken){ .tok = lexer_next_token(cur_lexer(pp)) };
    }
    *count = v.len;
    return v.data;
}

// The rest of the directive line as text, for `#error` and `#warning`
static const char *read_line_text(Preprocessor *pp) {
    Lexer *lex = cur_lexer(pp);
    while (*lex->current == ' ' || *lex->current == '\t') lex->current++;
    const char *start = lex->current;
    while (*lex->current && *lex->current != '\n') {
        if (lex->current[0] == '\\' && lex->current[1] == '\n') lex->current++;
        lex->current++;
    }
    const char *end = lex->current;
    while (end > start && isspace((unsigned char)end[-1])) end--;
    return pp_format(pp, "%.*s", (int)(end - start), start);
}

// Extra tokens after a directive that takes none (or no more)
static void end_directive(Preprocessor *pp, Token directive) {
    if (at_line_end(pp)) return;
    Token extra = lexer_next_token(cur_lexer(pp));
    pp_warning(pp, extra.span,
               pp_format(pp, "extra tokens at end of `#%.*s` directive", directive.length, directive.start),
               "ignored");
    skip_line(pp);
}

// ============================================================================
// 6. Macro expansion
// ============================================================================

static PPToken pp_read(Preprocessor *pp);
static bool expand_macro(Preprocessor *pp, PPToken *name);

// Expands `toks` on their own: a function-like macro at the end does not take
// arguments from what follows them
static ArenaVec expand_list(Preprocessor *pp, const PPToken *toks, size_t n) {
    ArenaVec out = {0};
    push_token(pp, (PPToken){ .tok = eof_token(), .is_sentinel = true });
    push_tokens(pp, toks, n);
    for (;;) {
        PPToken t = pp_read(pp);
        if (t.is_sentinel) break;
        if (is_ident_like(t.tok) && expand_macro(pp, &t)) continue;
        ARENA_VEC_PUSH(pp->arena, out, PPToken) = t;
    }
    return out;
}

// `#param`: the argument's spelling as a string literal
static PPToken stringize(Preprocessor *pp, const ArenaVec *arg, Token hash) {
    ArenaVec buf = {0};
    ARENA_VEC_PUSH(pp->arena, buf, char) = '"';
    const PPToken *toks = arg->data;
    for (size_t i = 0; i < arg->len; i++) {
        Token t = toks[i].tok;
        if (i > 0 && t.has_space) ARENA_VEC_PUSH(pp->arena, buf, char) = ' ';
        bool quoted = t.type == TOKEN_STRING || t.type == TOKEN_CHAR;
        for (int k = 0; k < t.length; k++) {
            char c = t.start[k];
            if (quoted && (c == '"' || c == '\\')) ARENA_VEC_PUSH(pp->arena, buf, char) = '\\';
            ARENA_VEC_PUSH(pp->arena, buf, char) = c;
        }
    }
    ARENA_VEC_PUSH(pp->arena, buf, char) = '"';
    ARENA_VEC_PUSH(pp->arena, buf, char) = '\0';
    return (PPToken){ .tok = token_with_text(pp, hash, TOKEN_STRING, buf.data) };
}

// `a ## b`: one token spelled as both together
static PPToken paste(Preprocessor *pp, PPToken a, PPToken b) {
    const char *text = pp_format(pp, "%.*s%.*s", a.tok.length, a.tok.start, b.tok.length, b.tok.start);
    Lexer lex;
    lexer_init(&lex, a.tok.span.file, text);
    Token t = lexer_next_token(&lex);
    if (t.type == TOKEN_ERROR || t.type == TOKEN_EOF || lexer_next_token(&lex).type != TOKEN_EOF) {
        pp_error(pp, b.tok.span,
                 pp_format(pp, "pasting `%.*s` and `%.*s` does not give a valid token",
                           a.tok.length, a.tok.start, b.tok.length, b.tok.start),
                 "pasted here");
        return a;
    }
    PPToken out = a;
    out.tok.type = t.type;
    out.tok.start = t.start;
    out.tok.length = t.length;
    out.is_placemarker = false;
    return out;
}

// Appends `t`; when `paste_to_last`, it is the right operand of `##`
static void append(Preprocessor *pp, ArenaVec *out, PPToken t, bool paste_to_last) {
    if (paste_to_last && out->len > 0) {
        PPToken *last = (PPToken *)out->data + (out->len - 1);
        if (last->is_placemarker) {
            *last = t;
        } else if (!t.is_placemarker) {
            *last = paste(pp, *last, t);
        }
        return;
    }
    ARENA_VEC_PUSH(pp->arena, *out, PPToken) = t;
}

// The body of `m` with its parameters replaced (C11 6.10.3.1-3). `args` is NULL for an
// object-like macro.
static ArenaVec substitute(Preprocessor *pp, Macro *m, ArenaVec *args) {
    ArenaVec out = {0};
    ArenaVec *expanded = m->param_count ? ARENA_ARRAY(pp->arena, ArenaVec, (size_t)m->param_count) : NULL;
    bool *is_expanded = m->param_count ? ARENA_ARRAY(pp->arena, bool, (size_t)m->param_count) : NULL;
    bool paste_next = false;
    int n = m->body_count;
    int va = m->is_variadic ? m->param_count - 1 : -1;

    for (int i = 0; i < n; i++) {
        Token bt = m->body[i];
        int p = m->body_param[i];

        // GNU `, ## __VA_ARGS__`: the comma goes when there are no variable arguments
        if (bt.type == TOKEN_COMMA && va >= 0 && i + 2 < n &&
            m->body[i + 1].type == TOKEN_HASH_HASH && m->body_param[i + 2] == va) {
            if (args[va].len == 0) {
                i += 2;
                continue;
            }
            append(pp, &out, (PPToken){ .tok = bt }, paste_next);
            paste_next = false;
            i += 1;
            continue;
        }

        if (bt.type == TOKEN_HASH_HASH) {
            paste_next = true;
            continue;
        }

        if (bt.type == TOKEN_HASH && m->is_function_like && i + 1 < n && m->body_param[i + 1] >= 0) {
            PPToken s = stringize(pp, &args[m->body_param[i + 1]], bt);
            s.tok.has_space = bt.has_space;
            append(pp, &out, s, paste_next);
            paste_next = false;
            i++;
            continue;
        }

        if (p >= 0) {
            bool paste_operand = paste_next || (i + 1 < n && m->body[i + 1].type == TOKEN_HASH_HASH);
            const ArenaVec *src;
            if (paste_operand) {
                src = &args[p];   // Operands of `##` are not macro-expanded first
                if (src->len == 0) {
                    append(pp, &out, (PPToken){ .tok = bt, .is_placemarker = true }, paste_next);
                }
            } else {
                if (!is_expanded[p]) {
                    pp->arg_depth++;
                    if (pp->arg_depth > PP_MAX_EXPANSION_DEPTH) {
                        expanded[p] = (ArenaVec){0};
                    } else {
                        expanded[p] = expand_list(pp, args[p].data, args[p].len);
                    }
                    pp->arg_depth--;
                    is_expanded[p] = true;
                }
                src = &expanded[p];
            }
            const PPToken *toks = src->data;
            for (size_t k = 0; k < src->len; k++) {
                PPToken t = toks[k];
                if (k == 0) t.tok.has_space = bt.has_space;
                append(pp, &out, t, k == 0 && paste_next);
            }
            paste_next = false;
            continue;
        }

        append(pp, &out, (PPToken){ .tok = bt }, paste_next);
        paste_next = false;
    }

    // Placemarkers only stand in for nothing while pasting
    PPToken *toks = out.data;
    size_t kept = 0;
    for (size_t i = 0; i < out.len; i++) {
        if (!toks[i].is_placemarker) toks[kept++] = toks[i];
    }
    out.len = kept;
    return out;
}

// Reads `( args )` after a function-like macro's name. The arguments are split at
// top-level commas; the last parameter of a variadic macro takes the rest.
static bool collect_args(Preprocessor *pp, Macro *m, const PPToken *name,
                         ArenaVec *args, PPToken *rparen) {
    *args = (ArenaVec){0};
    ArenaVec cur = {0};
    int depth = 0;
    for (;;) {
        PPToken t = pp_read(pp);
        if (t.is_sentinel || t.tok.type == TOKEN_EOF) {
            push_token(pp, t);
            pp_error(pp, name->tok.span,
                     pp_format(pp, "unterminated argument list invoking macro `%s`", m->name),
                     "no closing `)`");
            return false;
        }
        if (depth == 0 && t.tok.type == TOKEN_RPAREN) {
            *rparen = t;
            break;
        }
        if (depth == 0 && t.tok.type == TOKEN_COMMA &&
            !(m->is_variadic && (int)args->len == m->param_count - 1)) {
            ARENA_VEC_PUSH(pp->arena, *args, ArenaVec) = cur;
            cur = (ArenaVec){0};
            continue;
        }
        if (t.tok.type == TOKEN_LPAREN) depth++;
        if (t.tok.type == TOKEN_RPAREN) depth--;
        ARENA_VEC_PUSH(pp->arena, cur, PPToken) = t;
    }
    ARENA_VEC_PUSH(pp->arena, *args, ArenaVec) = cur;

    // `f()` passes no arguments to a macro without parameters, one empty one otherwise
    if (m->param_count == 0 && args->len == 1 && cur.len == 0) args->len = 0;
    // The variable arguments may be left out entirely
    if (m->is_variadic && (int)args->len == m->param_count - 1) {
        ARENA_VEC_PUSH(pp->arena, *args, ArenaVec) = (ArenaVec){0};
    }
    if ((int)args->len != m->param_count) {
        pp_error(pp, name->tok.span,
                 pp_format(pp, "macro `%s` takes %d argument%s, but %d %s given", m->name,
                           m->param_count - (m->is_variadic ? 1 : 0), m->param_count == 1 ? "" : "s",
                           (int)args->len, args->len == 1 ? "was" : "were"),
                 "in this macro call");
        return false;
    }
    return true;
}

// Queues the expansion of `name`, marked with `hs` and with where it was expanded
static void finish_expansion(Preprocessor *pp, ArenaVec *out, Hideset *hs, const PPToken *name) {
    // Point diagnostics at the outermost macro call in the source
    Span site = name->tok.span;
    if (name->hs && site.expanded_from_file) {
        site = (Span){ site.expanded_from_file, site.expanded_from_start, site.expanded_from_length,
                       site.expanded_from_line, NULL, NULL, 0, 0 };
    }
    PPToken *toks = out->data;
    for (size_t i = 0; i < out->len; i++) {
        toks[i].hs = hs_union(pp, toks[i].hs, hs);
        toks[i].tok.at_bol = false;
        toks[i].tok.span.expanded_from_file = site.file;
        toks[i].tok.span.expanded_from_start = site.start;
        toks[i].tok.span.expanded_from_length = site.length;
        toks[i].tok.span.expanded_from_line = site.line;
    }
    if (out->len > 0) toks[0].tok.has_space = name->tok.has_space;
    if (pp->queue.len + out->len > PP_MAX_QUEUED_TOKENS) {
        pp_error(pp, name->tok.span, "macro expansion is too large",
                 "this expands to more than 16 million tokens");
        return;
    }
    push_tokens(pp, toks, out->len);
}

static void pragma_pack(Preprocessor *pp, const char *args, Span span);
static const char *skip_blanks(const char *s);

// `_Pragma("...")`: only `pack` does something here; the operator is dropped
static void expand_pragma_operator(Preprocessor *pp, const PPToken *name) {
    PPToken lparen = pp_read(pp);
    PPToken str = lparen.tok.type == TOKEN_LPAREN ? pp_read(pp) : lparen;
    PPToken rparen = str.tok.type == TOKEN_STRING ? pp_read(pp) : str;
    if (lparen.tok.type != TOKEN_LPAREN || str.tok.type != TOKEN_STRING || rparen.tok.type != TOKEN_RPAREN) {
        if (rparen.is_sentinel || rparen.tok.type == TOKEN_EOF) push_token(pp, rparen);
        pp_error(pp, name->tok.span, "`_Pragma` takes a parenthesized string literal",
                 "expected `_Pragma(\"...\")`");
        return;
    }
    // `_Pragma("pack(push, 1)")`: the string without its quotes and escapes
    ArenaVec text = {0};
    for (int i = 1; i + 1 < str.tok.length; i++) {
        if (str.tok.start[i] == '\\' && i + 2 < str.tok.length) i++;
        ARENA_VEC_PUSH(pp->arena, text, char) = str.tok.start[i];
    }
    ARENA_VEC_PUSH(pp->arena, text, char) = '\0';
    const char *s = skip_blanks(text.data);
    if (strncmp(s, "pack", 4) == 0 && !isalnum((unsigned char)s[4]) && s[4] != '_') pragma_pack(pp, s + 4, name->tok.span);
}

static PPToken dynamic_token(Preprocessor *pp, const PPToken *name, TokenType type, const char *text) {
    PPToken t = { .tok = token_with_text(pp, name->tok, type, text) };
    t.hs = name->hs;
    return t;
}

static const char *string_literal_text(Preprocessor *pp, const char *s) {
    ArenaVec buf = {0};
    ARENA_VEC_PUSH(pp->arena, buf, char) = '"';
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') ARENA_VEC_PUSH(pp->arena, buf, char) = '\\';
        ARENA_VEC_PUSH(pp->arena, buf, char) = *s;
    }
    ARENA_VEC_PUSH(pp->arena, buf, char) = '"';
    ARENA_VEC_PUSH(pp->arena, buf, char) = '\0';
    return buf.data;
}

// Replaces the macro named by `name` with its expansion, ahead of the input. False when
// `name` is not a macro here (and then nothing was consumed).
static bool expand_macro(Preprocessor *pp, PPToken *name) {
    InternedStr id = tok_name(pp, name->tok);
    if (hs_contains(name->hs, id)) return false;
    Macro *m = find_macro(pp, id);
    if (!m) return false;

    if ((name->hs ? name->hs->len : 0) >= PP_MAX_EXPANSION_DEPTH) {
        pp_error(pp, name->tok.span, "macro expansion nested too deeply", "expansion depth limit reached here");
        return false;
    }

    PPToken result;
    switch (m->kind) {
        case MACRO_PLAIN:
            break;
        case MACRO_FILE:
            result = dynamic_token(pp, name, TOKEN_STRING,
                                   string_literal_text(pp, pp->file_top >= 0 ? cur_lexer(pp)->file : ""));
            push_token(pp, result);
            return true;
        case MACRO_LINE: {
            // In a macro's expansion: the line of the outermost macro call
            int line = name->hs && name->tok.span.expanded_from_line > 0 ? name->tok.span.expanded_from_line
                                                                         : name->tok.span.line;
            push_token(pp, dynamic_token(pp, name, TOKEN_NUMBER, pp_format(pp, "%d", line)));
            return true;
        }
        case MACRO_COUNTER:
            push_token(pp, dynamic_token(pp, name, TOKEN_NUMBER, pp_format(pp, "%d", pp->counter++)));
            return true;
        case MACRO_DATE:
        case MACRO_TIME: {
            time_t now = time(NULL);
            char buf[32];
            strftime(buf, sizeof(buf), m->kind == MACRO_DATE ? "\"%b %e %Y\"" : "\"%H:%M:%S\"", localtime(&now));
            push_token(pp, dynamic_token(pp, name, TOKEN_STRING, buf));
            return true;
        }
        case MACRO_HAS_INCLUDE:
        case MACRO_HAS_INCLUDE_NEXT:
        case MACRO_HAS_BUILTIN:
        case MACRO_HAS_ATTRIBUTE:
        case MACRO_HAS_FEATURE:
            pp_error(pp, name->tok.span, pp_format(pp, "`%s` can only be used in `#if` and `#elif`", id),
                     "outside a conditional directive");
            return false;
        case MACRO_PRAGMA:
            expand_pragma_operator(pp, name);
            return true;
    }

    ArenaVec out;
    Hideset *hs;
    if (!m->is_function_like) {
        hs = hs_add(pp, name->hs, id);
        out = substitute(pp, m, NULL);
    } else {
        // Not followed by `(`: the name is an ordinary identifier
        PPToken next = pp_read(pp);
        if (next.is_sentinel || next.tok.type != TOKEN_LPAREN) {
            push_token(pp, next);
            return false;
        }
        ArenaVec args;
        PPToken rparen;
        if (!collect_args(pp, m, name, &args, &rparen)) return true;
        hs = hs_add(pp, hs_intersect(pp, name->hs, rparen.hs), id);
        out = substitute(pp, m, args.data);
    }
    finish_expansion(pp, &out, hs, name);
    return true;
}

// ============================================================================
// 7. `#if` expressions
// ============================================================================

typedef struct {
    int64_t v;
    bool is_unsigned;
} PPValue;

typedef struct {
    Preprocessor *pp;
    const PPToken *toks;
    size_t n;
    size_t pos;
    bool failed;
    Span end_span;      // Where a missing token is reported
} IfParser;

static void if_error(IfParser *ip, Span span, const char *message, const char *label) {
    if (!ip->failed) pp_error(ip->pp, span, message, label);
    ip->failed = true;
}

static const Token *if_peek(IfParser *ip) {
    return ip->pos < ip->n ? &ip->toks[ip->pos].tok : NULL;
}

static bool if_match(IfParser *ip, TokenType type) {
    const Token *t = if_peek(ip);
    if (t && t->type == type) {
        ip->pos++;
        return true;
    }
    return false;
}

static PPValue if_number(IfParser *ip, Token t) {
    char text[128];
    if (t.length >= (int)sizeof(text)) {
        if_error(ip, t.span, "integer constant is too large", "does not fit in 64 bits");
        return (PPValue){0, false};
    }
    memcpy(text, t.start, (size_t)t.length);
    text[t.length] = '\0';

    bool is_hex = text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    bool is_bin = text[0] == '0' && (text[1] == 'b' || text[1] == 'B');
    if (!is_hex && (strchr(text, '.') || strpbrk(text, "eE"))) {
        if_error(ip, t.span, "floating-point constant in preprocessor expression",
                 "`#if` works on integers only");
        return (PPValue){0, false};
    }

    errno = 0;
    char *end;
    unsigned long long v = is_bin ? strtoull(text + 2, &end, 2) : strtoull(text, &end, 0);
    bool is_unsigned = false;
    int longs = 0;
    for (; *end; end++) {
        if ((*end == 'u' || *end == 'U') && !is_unsigned) {
            is_unsigned = true;
        } else if ((*end == 'l' || *end == 'L') && longs < 2) {
            longs++;
        } else {
            if_error(ip, t.span, pp_format(ip->pp, "invalid integer constant `%s`", text),
                     "in this `#if` expression");
            return (PPValue){0, false};
        }
    }
    if (errno == ERANGE) {
        if_error(ip, t.span, "integer constant is too large", "does not fit in 64 bits");
        return (PPValue){0, false};
    }
    // Too large for intmax_t: it is unsigned, as with gcc
    if (v > INT64_MAX) is_unsigned = true;
    return (PPValue){ (int64_t)v, is_unsigned };
}

static PPValue if_char(IfParser *ip, Token t) {
    const char *p = t.start + 1;
    int c;
    if (*p == '\\') {
        p++;
        switch (*p) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'a': c = '\a'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'v': c = '\v'; break;
            case 'x':
                c = (int)strtol(p + 1, NULL, 16);
                break;
            default:
                if (*p >= '0' && *p <= '7') {
                    c = 0;
                    for (int k = 0; k < 3 && *p >= '0' && *p <= '7'; k++, p++) c = c * 8 + (*p - '0');
                } else {
                    c = (unsigned char)*p;
                }
        }
    } else {
        c = (unsigned char)*p;
    }
    (void)ip;
    return (PPValue){ (signed char)c, false };   // `char` is signed on x86-64
}

static PPValue if_conditional(IfParser *ip, bool eval);

static PPValue if_primary(IfParser *ip, bool eval) {
    const Token *t = if_peek(ip);
    if (!t) {
        if_error(ip, ip->end_span, "expected a value in `#if` expression", "expression ends here");
        return (PPValue){0, false};
    }
    ip->pos++;
    switch (t->type) {
        case TOKEN_NUMBER: return if_number(ip, *t);
        case TOKEN_CHAR: return if_char(ip, *t);
        case TOKEN_LPAREN: {
            PPValue v = if_conditional(ip, eval);
            if (!if_match(ip, TOKEN_RPAREN)) {
                const Token *at = if_peek(ip);
                if_error(ip, at ? at->span : ip->end_span, "expected `)` in `#if` expression", "missing `)`");
            }
            return v;
        }
        default:
            break;
    }
    // Identifiers left after macro expansion are 0 (C11 6.10.1p4)
    if (is_ident_like(*t)) return (PPValue){0, false};
    if_error(ip, t->span, pp_format(ip->pp, "`%.*s` cannot be used in a `#if` expression", t->length, t->start),
             "not an integer expression");
    return (PPValue){0, false};
}

static PPValue if_unary(IfParser *ip, bool eval) {
    const Token *t = if_peek(ip);
    if (t && (t->type == TOKEN_PLUS || t->type == TOKEN_MINUS || t->type == TOKEN_TILDE || t->type == TOKEN_BANG)) {
        ip->pos++;
        PPValue v = if_unary(ip, eval);
        switch (t->type) {
            case TOKEN_MINUS: v.v = (int64_t)(0 - (uint64_t)v.v); break;
            case TOKEN_TILDE: v.v = ~v.v; break;
            case TOKEN_BANG: v = (PPValue){ v.v == 0, false }; break;
            default: break;
        }
        return v;
    }
    return if_primary(ip, eval);
}

static int binary_prec(TokenType type) {
    switch (type) {
        case TOKEN_PIPE_PIPE: return 1;
        case TOKEN_AMP_AMP: return 2;
        case TOKEN_PIPE: return 3;
        case TOKEN_CARET: return 4;
        case TOKEN_AMPERSAND: return 5;
        case TOKEN_EQUAL_EQUAL: case TOKEN_BANG_EQUAL: return 6;
        case TOKEN_LT: case TOKEN_GT: case TOKEN_LT_EQUAL: case TOKEN_GT_EQUAL: return 7;
        case TOKEN_LSHIFT: case TOKEN_RSHIFT: return 8;
        case TOKEN_PLUS: case TOKEN_MINUS: return 9;
        case TOKEN_STAR: case TOKEN_SLASH: case TOKEN_PERCENT: return 10;
        default: return 0;
    }
}

static PPValue shift(PPValue l, int64_t count, bool left) {
    if (count < 0) {
        left = !left;
        count = count == INT64_MIN ? 64 : -count;
    }
    if (left) {
        l.v = count >= 64 ? 0 : (int64_t)((uint64_t)l.v << count);
    } else if (l.is_unsigned) {
        l.v = count >= 64 ? 0 : (int64_t)((uint64_t)l.v >> count);
    } else {
        l.v = count >= 64 ? (l.v < 0 ? -1 : 0) : l.v >> count;
    }
    return l;
}

static PPValue apply_binary(IfParser *ip, const Token *op, PPValue l, PPValue r, bool eval) {
    bool u = l.is_unsigned || r.is_unsigned;
    uint64_t a = (uint64_t)l.v, b = (uint64_t)r.v;
    switch (op->type) {
        case TOKEN_PIPE_PIPE: return (PPValue){ l.v != 0 || r.v != 0, false };
        case TOKEN_AMP_AMP: return (PPValue){ l.v != 0 && r.v != 0, false };
        case TOKEN_PIPE: return (PPValue){ (int64_t)(a | b), u };
        case TOKEN_CARET: return (PPValue){ (int64_t)(a ^ b), u };
        case TOKEN_AMPERSAND: return (PPValue){ (int64_t)(a & b), u };
        case TOKEN_EQUAL_EQUAL: return (PPValue){ a == b, false };
        case TOKEN_BANG_EQUAL: return (PPValue){ a != b, false };
        case TOKEN_LT: return (PPValue){ u ? a < b : l.v < r.v, false };
        case TOKEN_GT: return (PPValue){ u ? a > b : l.v > r.v, false };
        case TOKEN_LT_EQUAL: return (PPValue){ u ? a <= b : l.v <= r.v, false };
        case TOKEN_GT_EQUAL: return (PPValue){ u ? a >= b : l.v >= r.v, false };
        case TOKEN_LSHIFT:
        case TOKEN_RSHIFT: {
            int64_t count = r.is_unsigned && r.v < 0 ? 64 : r.v;
            return shift(l, count, op->type == TOKEN_LSHIFT);
        }
        case TOKEN_PLUS: return (PPValue){ (int64_t)(a + b), u };
        case TOKEN_MINUS: return (PPValue){ (int64_t)(a - b), u };
        case TOKEN_STAR: return (PPValue){ (int64_t)(a * b), u };
        case TOKEN_SLASH:
        case TOKEN_PERCENT: {
            if (b == 0) {
                if (eval) if_error(ip, op->span, "division by zero in `#if` expression", "divides by zero");
                return (PPValue){0, u};
            }
            bool div = op->type == TOKEN_SLASH;
            if (u) return (PPValue){ (int64_t)(div ? a / b : a % b), true };
            if (l.v == INT64_MIN && r.v == -1) return (PPValue){ div ? INT64_MIN : 0, false };
            return (PPValue){ div ? l.v / r.v : l.v % r.v, false };
        }
        default:
            return l;
    }
}

static PPValue if_binary(IfParser *ip, int min_prec, bool eval) {
    PPValue lhs = if_unary(ip, eval);
    for (;;) {
        const Token *op = if_peek(ip);
        int prec = op ? binary_prec(op->type) : 0;
        if (prec == 0 || prec < min_prec) return lhs;
        ip->pos++;
        bool rhs_eval = eval;
        if (op->type == TOKEN_PIPE_PIPE) rhs_eval = eval && lhs.v == 0;
        if (op->type == TOKEN_AMP_AMP) rhs_eval = eval && lhs.v != 0;
        PPValue rhs = if_binary(ip, prec + 1, rhs_eval);
        lhs = apply_binary(ip, op, lhs, rhs, eval);
    }
}

static PPValue if_conditional(IfParser *ip, bool eval) {
    PPValue cond = if_binary(ip, 1, eval);
    if (!if_match(ip, TOKEN_QUESTION)) return cond;
    PPValue a = if_conditional(ip, eval && cond.v != 0);
    if (!if_match(ip, TOKEN_COLON)) {
        const Token *at = if_peek(ip);
        if_error(ip, at ? at->span : ip->end_span, "expected `:` in `#if` expression", "missing `:`");
        return a;
    }
    PPValue b = if_conditional(ip, eval && cond.v == 0);
    bool u = a.is_unsigned || b.is_unsigned;
    return (PPValue){ cond.v != 0 ? a.v : b.v, u };
}

static const char *find_include(Preprocessor *pp, const char *name, bool angle, bool is_next,
                                int *found_index, const char **content);

// `__has_include("file")` or `__has_include(<file>)`, read raw from the queue
static PPToken eval_has_include(Preprocessor *pp, const PPToken *name, bool is_next) {
    PPToken result = { .tok = token_with_text(pp, name->tok, TOKEN_NUMBER, "0") };
    PPToken t = pp_read(pp);
    if (t.tok.type != TOKEN_LPAREN) {
        if (t.is_sentinel) push_token(pp, t);
        pp_error(pp, name->tok.span, "`__has_include` takes a parenthesized header name",
                 "expected `(`");
        return result;
    }
    const char *file = NULL;
    bool angle = false;
    t = pp_read(pp);
    if (t.tok.type == TOKEN_STRING) {
        file = pp_format(pp, "%.*s", t.tok.length - 2, t.tok.start + 1);
    } else if (t.tok.type == TOKEN_LT) {
        ArenaVec buf = {0};
        for (;;) {
            t = pp_read(pp);
            if (t.is_sentinel || t.tok.type == TOKEN_GT) break;
            if (buf.len > 0 && t.tok.has_space) ARENA_VEC_PUSH(pp->arena, buf, char) = ' ';
            for (int k = 0; k < t.tok.length; k++) ARENA_VEC_PUSH(pp->arena, buf, char) = t.tok.start[k];
        }
        if (t.is_sentinel) {
            push_token(pp, t);
            pp_error(pp, name->tok.span, "missing `>` in `__has_include`", "header name not closed");
            return result;
        }
        ARENA_VEC_PUSH(pp->arena, buf, char) = '\0';
        file = buf.data;
        angle = true;
    }
    PPToken close = file ? pp_read(pp) : t;
    if (!file || close.tok.type != TOKEN_RPAREN) {
        if (close.is_sentinel) push_token(pp, close);
        pp_error(pp, name->tok.span, "`__has_include` takes a parenthesized header name",
                 "expected `(\"file\")` or `(<file>)`");
        return result;
    }
    int index;
    const char *content;
    if (find_include(pp, file, angle, is_next, &index, &content)) {
        result.tok = token_with_text(pp, name->tok, TOKEN_NUMBER, "1");
    }
    return result;
}

// The built-in functions and types this compiler has, for `__has_builtin`
static const char *const BUILTINS[] = {
    "__builtin_unreachable", "__builtin_trap", "__builtin_expect", "__builtin_complex", "__builtin_constant_p",
    "__builtin_ia32_pause", "__builtin_prefetch",
    "__builtin_huge_val", "__builtin_huge_valf", "__builtin_inf", "__builtin_inff", "__builtin_nan", "__builtin_nanf",
    "__builtin_nans", "__builtin_nansf", "__builtin_signbit", "__builtin_signbitf", "__builtin_isgreater",
    "__builtin_isgreaterequal", "__builtin_isless", "__builtin_islessequal", "__builtin_islessgreater",
    "__builtin_isunordered", "__builtin_clz", "__builtin_clzl", "__builtin_clzll", "__builtin_ctz", "__builtin_ctzl",
    "__builtin_ctzll", "__builtin_popcount", "__builtin_popcountl", "__builtin_popcountll", "__builtin_ffs",
    "__builtin_ffsl", "__builtin_ffsll", "__builtin_parity", "__builtin_parityl", "__builtin_parityll",
    "__builtin_bswap16", "__builtin_bswap32", "__builtin_bswap64",
    "__builtin_offsetof", "__builtin_va_list",
    "__atomic_load_n", "__atomic_store_n", "__atomic_exchange_n", "__atomic_compare_exchange_n", "__atomic_load",
    "__atomic_store", "__atomic_exchange", "__atomic_compare_exchange", "__atomic_fetch_add", "__atomic_add_fetch",
    "__sync_fetch_and_add", "__sync_add_and_fetch", "__atomic_fetch_sub", "__atomic_sub_fetch",
    "__sync_fetch_and_sub", "__sync_sub_and_fetch", "__atomic_fetch_and", "__atomic_and_fetch",
    "__sync_fetch_and_and", "__sync_and_and_fetch", "__atomic_fetch_or", "__atomic_or_fetch", "__sync_fetch_and_or",
    "__sync_or_and_fetch", "__atomic_fetch_xor", "__atomic_xor_fetch", "__sync_fetch_and_xor",
    "__sync_xor_and_fetch", "__atomic_fetch_nand", "__atomic_nand_fetch", "__sync_fetch_and_nand",
    "__sync_nand_and_fetch", "__atomic_test_and_set", "__atomic_clear", "__atomic_thread_fence",
    "__atomic_signal_fence", "__atomic_always_lock_free", "__atomic_is_lock_free", "__sync_bool_compare_and_swap",
    "__sync_val_compare_and_swap", "__sync_lock_test_and_set", "__sync_lock_release", "__sync_synchronize",
};

// The attributes `__has_attribute` answers 1 for: those the compiler honors, and the hints
// it may ignore without changing what the program does. Not those it refuses (`cleanup`,
// `vector_size`), nor others it would ignore wrongly (`ifunc`, `tls_model`, ...).
static const char *const ATTRIBUTES[] = {
    "weak", "section", "alias", "packed", "aligned", "mode", "noreturn", "transparent_union", "constructor", "destructor", "unused", "used", "deprecated", "unavailable", "noinline",
    "always_inline", "cold", "hot", "pure", "const", "malloc", "alloc_size", "alloc_align", "assume_aligned",
    "nonnull", "returns_nonnull", "nothrow", "leaf", "format", "format_arg", "sentinel", "warn_unused_result",
    "may_alias", "fallthrough", "flatten", "artificial", "error", "warning", "nonstring", "access",
    "no_sanitize", "no_sanitize_address", "no_sanitize_undefined", "no_instrument_function", "noclone", "noipa",
    "optimize", "target", "visibility", "designated_init", "expected_throw", "counted_by", "copy",
    "externally_visible", "no_reorder", "noplt", "retain", "maybe_unused", "nodiscard", "no_stack_protector",
    "no_split_stack", "no_profile_instrument_function", "null_terminated_string_arg", "fd_arg", "fd_arg_read",
    "fd_arg_write", "tainted_args",
};

// The C11 features `__has_feature` and `__has_extension` answer 1 for
static const char *const FEATURES[] = {
    "c_alignas", "c_alignof", "c_atomic", "c_generic_selections", "c_static_assert", "c_thread_local",
};

// Library functions that gcc also has as `__builtin_NAME`: a call of `__builtin_memcpy` is
// one of `memcpy`, which the program declares
static const char *const LIBRARY_BUILTINS[] = {
    "memcpy", "memmove", "memset", "memcmp", "memchr", "strlen", "strcmp", "strncmp", "strcpy", "strncpy",
    "strcat", "strchr", "strrchr", "strstr", "abs", "labs", "llabs", "fabs", "fabsf", "floor", "floorf", "ceil",
    "ceilf", "round", "roundf", "trunc", "truncf", "sqrt", "sqrtf", "fmod", "pow", "exp", "log", "log2", "log10",
    "sin", "cos", "fmin", "fmax", "copysign", "malloc", "calloc", "realloc", "free", "abort", "exit",
    "printf", "fprintf", "snprintf", "sprintf", "puts", "putchar",
};

bool pp_is_library_builtin(const char *name, size_t len) {
    if (len <= 10 || memcmp(name, "__builtin_", 10) != 0) return false;
    for (size_t i = 0; i < sizeof(LIBRARY_BUILTINS) / sizeof(LIBRARY_BUILTINS[0]); i++) {
        if (strlen(LIBRARY_BUILTINS[i]) == len - 10 && memcmp(LIBRARY_BUILTINS[i], name + 10, len - 10) == 0) return true;
    }
    return false;
}

// `__has_builtin(name)` and the others, read raw from the queue: 1 if `name` is in `names`
static PPToken eval_has_name(Preprocessor *pp, const PPToken *name, const char *const *names, size_t count) {
    PPToken result = { .tok = token_with_text(pp, name->tok, TOKEN_NUMBER, "0") };
    PPToken open = pp_read(pp);
    PPToken word = open.tok.type == TOKEN_LPAREN ? pp_read(pp) : open;
    PPToken close = word.is_sentinel || !is_ident_like(word.tok) ? word : pp_read(pp);
    if (open.tok.type != TOKEN_LPAREN || !is_ident_like(word.tok) || close.tok.type != TOKEN_RPAREN) {
        // Up to the `)`, so that it gives one error
        while (open.tok.type == TOKEN_LPAREN && !close.is_sentinel && close.tok.type != TOKEN_RPAREN) close = pp_read(pp);
        if (close.is_sentinel) push_token(pp, close);
        pp_error(pp, name->tok.span, pp_format(pp, "`%s` takes a parenthesized name", tok_name(pp, name->tok)),
                 "expected `(name)`");
        return result;
    }
    // `__packed__` is `packed`
    const char *s = word.tok.start;
    int len = word.tok.length;
    if (names == ATTRIBUTES && len > 4 && s[0] == '_' && s[1] == '_' && s[len - 1] == '_' && s[len - 2] == '_') {
        s += 2;
        len -= 4;
    }
    bool found = names == BUILTINS && pp_is_library_builtin(s, (size_t)len);
    for (size_t i = 0; i < count && !found; i++) {
        found = (int)strlen(names[i]) == len && memcmp(names[i], s, len) == 0;
    }
    if (found) result.tok = token_with_text(pp, name->tok, TOKEN_NUMBER, "1");
    return result;
}

// `defined X` or `defined(X)`, read raw from the queue
static PPToken eval_defined(Preprocessor *pp, const PPToken *op) {
    PPToken t = pp_read(pp);
    bool paren = t.tok.type == TOKEN_LPAREN;
    if (paren) t = pp_read(pp);
    bool ok = !t.is_sentinel && is_ident_like(t.tok);
    bool defined = ok && find_macro(pp, tok_name(pp, t.tok)) != NULL;
    if (ok && paren) {
        PPToken close = pp_read(pp);
        if (close.tok.type != TOKEN_RPAREN) {
            if (close.is_sentinel) push_token(pp, close);
            ok = false;
        }
    } else if (t.is_sentinel) {
        push_token(pp, t);
    }
    if (!ok) {
        pp_error(pp, op->tok.span, "`defined` takes a macro name", "expected `defined NAME` or `defined(NAME)`");
    }
    return (PPToken){ .tok = token_with_text(pp, op->tok, TOKEN_NUMBER, defined ? "1" : "0") };
}

// Evaluates the rest of a `#if` or `#elif` line
static bool eval_condition(Preprocessor *pp, Token directive) {
    size_t n;
    PPToken *line = read_line(pp, &n);
    if (n == 0) {
        pp_error(pp, directive.span,
                 pp_format(pp, "`#%.*s` with no expression", directive.length, directive.start),
                 "expected a condition");
        return false;
    }

    // Macro-expand, replacing `defined` and `__has_include` first (also when a macro
    // produced them, as gcc does)
    ArenaVec out = {0};
    push_token(pp, (PPToken){ .tok = eof_token(), .is_sentinel = true });
    push_tokens(pp, line, n);
    for (;;) {
        PPToken t = pp_read(pp);
        if (t.is_sentinel) break;
        if (is_ident_like(t.tok)) {
            InternedStr id = tok_name(pp, t.tok);
            Macro *m = find_macro(pp, id);
            if (id == pp->s_defined) {
                t = eval_defined(pp, &t);
            } else if (m && (m->kind == MACRO_HAS_INCLUDE || m->kind == MACRO_HAS_INCLUDE_NEXT)) {
                t = eval_has_include(pp, &t, m->kind == MACRO_HAS_INCLUDE_NEXT);
            } else if (m && m->kind == MACRO_HAS_BUILTIN) {
                t = eval_has_name(pp, &t, BUILTINS, sizeof(BUILTINS) / sizeof(BUILTINS[0]));
            } else if (m && m->kind == MACRO_HAS_ATTRIBUTE) {
                t = eval_has_name(pp, &t, ATTRIBUTES, sizeof(ATTRIBUTES) / sizeof(ATTRIBUTES[0]));
            } else if (m && m->kind == MACRO_HAS_FEATURE) {
                t = eval_has_name(pp, &t, FEATURES, sizeof(FEATURES) / sizeof(FEATURES[0]));
            } else if (expand_macro(pp, &t)) {
                continue;
            }
        }
        ARENA_VEC_PUSH(pp->arena, out, PPToken) = t;
    }

    Token last = line[n - 1].tok;
    IfParser ip = { pp, out.data, out.len, 0, false, last.span };
    PPValue v = if_conditional(&ip, true);
    if (!ip.failed && ip.pos < ip.n) {
        Token extra = ip.toks[ip.pos].tok;
        if_error(&ip, extra.span,
                 pp_format(pp, "unexpected `%.*s` in `#if` expression", extra.length, extra.start),
                 "expected an operator or the end of the line");
    }
    return !ip.failed && v.v != 0;
}

// ============================================================================
// 8. Directives
// ============================================================================

static void handle_define(Preprocessor *pp, Token directive) {
    if (at_line_end(pp)) {
        pp_error(pp, directive.span, "no macro name given in `#define`", "expected a name");
        return;
    }
    Lexer *lex = cur_lexer(pp);
    Token name = lexer_next_token(lex);
    if (!is_ident_like(name)) {
        pp_error(pp, name.span, "macro names must be identifiers", "not an identifier");
        skip_line(pp);
        return;
    }
    Macro *m = ARENA_NEW(pp->arena, Macro);
    m->name = tok_name(pp, name);
    m->kind = MACRO_PLAIN;
    m->is_defined = true;
    if (m->name == pp->s_defined) {
        pp_error(pp, name.span, "`defined` cannot be used as a macro name", "reserved by the preprocessor");
        skip_line(pp);
        return;
    }

    // Function-like only when `(` follows the name with no space between
    while (lex->current[0] == '\\' && lex->current[1] == '\n') {
        lex->current += 2;
        lex->line++;
    }
    if (*lex->current == '(') {
        m->is_function_like = true;
        lexer_next_token(lex);
        ArenaVec params = {0};
        for (;;) {
            if (at_line_end(pp)) {
                pp_error(pp, name.span, "missing `)` in macro parameter list", "parameter list not closed");
                return;
            }
            Token p = lexer_next_token(lex);
            if (p.type == TOKEN_RPAREN && params.len == 0) break;
            InternedStr pname;
            if (p.type == TOKEN_ELLIPSIS) {
                pname = pp->s_va_args;
                m->is_variadic = true;
            } else if (is_ident_like(p)) {
                pname = tok_name(pp, p);
                if (pname == pp->s_va_args) {
                    pp_error(pp, p.span, "`__VA_ARGS__` can only name the `...` arguments",
                             "use `...` instead");
                }
                for (size_t i = 0; i < params.len; i++) {
                    if (((InternedStr *)params.data)[i] == pname) {
                        pp_error(pp, p.span, pp_format(pp, "duplicate macro parameter `%s`", pname),
                                 "already a parameter");
                    }
                }
                // GNU `name...`: a named variadic parameter
                if (!at_line_end(pp) && lex->current[0] == '.' && lex->current[1] == '.' && lex->current[2] == '.') {
                    lexer_next_token(lex);
                    m->is_variadic = true;
                }
            } else {
                pp_error(pp, p.span, "expected a parameter name in macro definition", "not a parameter name");
                skip_line(pp);
                return;
            }
            ARENA_VEC_PUSH(pp->arena, params, InternedStr) = pname;
            Token sep = at_line_end(pp) ? eof_token() : lexer_next_token(lex);
            if (sep.type == TOKEN_RPAREN) break;
            if (sep.type != TOKEN_COMMA || m->is_variadic) {
                pp_error(pp, sep.type == TOKEN_EOF ? name.span : sep.span,
                         m->is_variadic ? "expected `)` after `...` in macro parameter list"
                                        : "expected `,` or `)` in macro parameter list",
                         "in this macro definition");
                skip_line(pp);
                return;
            }
        }
        m->params = params.data;
        m->param_count = (int)params.len;
    }

    ArenaVec body = {0};
    while (!at_line_end(pp)) ARENA_VEC_PUSH(pp->arena, body, Token) = lexer_next_token(lex);
    m->body = body.data;
    m->body_count = (int)body.len;
    m->body_param = ARENA_ARRAY(pp->arena, int, body.len ? body.len : 1);
    for (int i = 0; i < m->body_count; i++) {
        m->body_param[i] = -1;
        if (!m->is_function_like || !is_ident_like(m->body[i])) continue;
        InternedStr id = tok_name(pp, m->body[i]);
        for (int k = 0; k < m->param_count; k++) {
            if (m->params[k] == id) m->body_param[i] = k;
        }
    }

    for (int i = 0; i < m->body_count; i++) {
        Token t = m->body[i];
        if (t.type == TOKEN_HASH_HASH && (i == 0 || i == m->body_count - 1)) {
            pp_error(pp, t.span, "`##` cannot be at either end of a macro body", "needs a token on both sides");
            return;
        }
        if (t.type == TOKEN_HASH && m->is_function_like &&
            (i + 1 == m->body_count || m->body_param[i + 1] < 0)) {
            pp_error(pp, t.span, "`#` must be followed by a macro parameter", "nothing to stringize");
            return;
        }
    }

    // glibc and others define `__attribute__(x)` as nothing for compilers that do not say
    // they are GCC. That would drop `packed` and `aligned` and give structs the wrong
    // layout, so system headers cannot; a program that does it is only warned.
    if (m->is_function_like && m->body_count == 0 &&
        (strcmp(m->name, "__attribute__") == 0 || strcmp(m->name, "__attribute") == 0)) {
        if (pp->files[pp->file_top].is_system) return;
        pp_warning(pp, name.span, pp_format(pp, "this makes every `%s` disappear, even `packed` and `aligned`", m->name),
                   "cc_rust supports attributes: this is not needed");
    }

    MacroSlot *slot = macro_slot(pp, m->name, true);
    if (slot->macro && !macros_identical(slot->macro, m)) {
        pp_warning(pp, name.span, pp_format(pp, "macro `%s` redefined", m->name),
                   "this definition replaces the earlier one");
    }
    slot->macro = m;
}

static void handle_undef(Preprocessor *pp, Token directive) {
    if (at_line_end(pp)) {
        pp_error(pp, directive.span, "no macro name given in `#undef`", "expected a name");
        return;
    }
    Token name = lexer_next_token(cur_lexer(pp));
    if (!is_ident_like(name)) {
        pp_error(pp, name.span, "macro names must be identifiers", "not an identifier");
        skip_line(pp);
        return;
    }
    MacroSlot *slot = macro_slot(pp, tok_name(pp, name), false);
    if (slot) slot->macro = NULL;
    end_directive(pp, directive);
}

// Finds a header: "..." first in the including file's directory, then (like <...>) in
// the -I directories, the compiler's own headers and the system directories.
// `#include_next` continues after the directory the current file was found in.
static const char *find_include(Preprocessor *pp, const char *name, bool angle, bool is_next,
                                int *found_index, const char **content) {
    *found_index = -1;
    *content = NULL;
    if (name[0] == '\0') return NULL;
    if (name[0] == '/') {
        *content = read_file_into_arena(pp->arena, name);
        return *content ? intern_cstr(pp->interner, name) : NULL;
    }

    const PPFile *cur = pp->file_top >= 0 ? &pp->files[pp->file_top] : NULL;
    int start = 0;
    if (is_next && cur && cur->search_index >= 0) {
        start = cur->search_index + 1;
    } else if (!angle && cur) {
        const char *path = pp_format(pp, "%s%s", cur->dir, name);
        *content = read_file_into_arena(pp->arena, path);
        if (*content) return intern_cstr(pp->interner, path);
    }

    const InternedStr *dirs = pp->include_dirs.data;
    for (int i = start; i < (int)pp->include_dirs.len; i++) {
        if (dirs[i] == BUILTIN_DIR) {
            *content = builtin_header(name);
            if (*content) {
                *found_index = i;
                return intern_cstr(pp->interner, pp_format(pp, "%s/%s", BUILTIN_DIR, name));
            }
            continue;
        }
        const char *path = pp_format(pp, "%s/%s", dirs[i], name);
        *content = read_file_into_arena(pp->arena, path);
        if (*content) {
            *found_index = i;
            return intern_cstr(pp->interner, path);
        }
    }
    return NULL;
}

static void handle_include(Preprocessor *pp, Token hash, Token directive, bool is_next) {
    Lexer *lex = cur_lexer(pp);
    lexer_skip_whitespace(lex);
    const char *name = NULL;
    bool angle = false;

    if (!lex->at_bol && (*lex->current == '"' || *lex->current == '<')) {
        char close = *lex->current == '"' ? '"' : '>';
        const char *start = ++lex->current;
        while (*lex->current && *lex->current != close && *lex->current != '\n') lex->current++;
        if (*lex->current != close) {
            pp_error(pp, directive.span, pp_format(pp, "missing terminating `%c` in `#include`", close),
                     "header name not closed");
            skip_line(pp);
            return;
        }
        name = intern_slice(pp->interner, start, (size_t)(lex->current - start));
        lex->current++;
        angle = close == '>';
        end_directive(pp, directive);
    } else {
        // `#include MACRO`: the expansion must form "file" or <file>
        size_t n;
        PPToken *line = read_line(pp, &n);
        ArenaVec exp = expand_list(pp, line, n);
        const PPToken *toks = exp.data;
        if (exp.len >= 1 && toks[0].tok.type == TOKEN_STRING) {
            name = pp_format(pp, "%.*s", toks[0].tok.length - 2, toks[0].tok.start + 1);
        } else if (exp.len >= 2 && toks[0].tok.type == TOKEN_LT) {
            ArenaVec buf = {0};
            size_t i = 1;
            for (; i < exp.len && toks[i].tok.type != TOKEN_GT; i++) {
                if (i > 1 && toks[i].tok.has_space) ARENA_VEC_PUSH(pp->arena, buf, char) = ' ';
                for (int k = 0; k < toks[i].tok.length; k++) {
                    ARENA_VEC_PUSH(pp->arena, buf, char) = toks[i].tok.start[k];
                }
            }
            if (i < exp.len) {
                ARENA_VEC_PUSH(pp->arena, buf, char) = '\0';
                name = buf.data;
                angle = true;
            }
        }
        if (!name) {
            pp_error(pp, directive.span, "`#include` expects \"FILENAME\" or <FILENAME>",
                     "no header name follows");
            return;
        }
    }

    int index;
    const char *content;
    InternedStr path = find_include(pp, name, angle, is_next, &index, &content);
    if (!path) {
        pp_error(pp, hash.span, pp_format(pp, "cannot find included header file `%s`", name), "file not found");
        return;
    }
    const InternedStr *once = pp->once_files.data;
    for (size_t i = 0; i < pp->once_files.len; i++) {
        if (once[i] == path) return;
    }
    if (pp->file_top + 1 >= PP_MAX_INCLUDE_DEPTH) {
        pp_error(pp, hash.span, "`#include` nested too deeply (is a header including itself?)",
                 "include depth limit reached here");
        return;
    }
    bool is_system = index >= 0 ? index >= pp->first_system_dir : pp->files[pp->file_top].is_system;
    push_file(pp, path, content, index, is_system, hash.span);
}

// `#line N "file"` and gcc's `# N "file"` line markers
static void handle_line(Preprocessor *pp, Token directive, PPToken *first, bool is_marker) {
    size_t n;
    PPToken *rest = read_line(pp, &n);
    ArenaVec v = {0};
    if (first) ARENA_VEC_PUSH(pp->arena, v, PPToken) = *first;
    for (size_t i = 0; i < n; i++) ARENA_VEC_PUSH(pp->arena, v, PPToken) = rest[i];
    ArenaVec exp = is_marker ? v : expand_list(pp, v.data, v.len);
    const PPToken *toks = exp.data;

    bool ok = exp.len >= 1 && toks[0].tok.type == TOKEN_NUMBER;
    for (int k = 0; ok && k < toks[0].tok.length; k++) ok = isdigit((unsigned char)toks[0].tok.start[k]);
    if (!ok || (exp.len >= 2 && toks[1].tok.type != TOKEN_STRING) || (!is_marker && exp.len > 2)) {
        pp_error(pp, directive.span, "`#line` expects a line number and an optional file name",
                 "malformed line directive");
        return;
    }
    // Reading the line moved past its newline: the next line gets the number
    Lexer *lex = cur_lexer(pp);
    lex->line = (int)strtol(toks[0].tok.start, NULL, 10);
    if (exp.len >= 2) {
        lex->file = intern_slice(pp->interner, toks[1].tok.start + 1, (size_t)toks[1].tok.length - 2);
    }
}

int pp_pack(const Preprocessor *pp) {
    return pp->pack;
}

static const char *skip_blanks(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

// A word of `#pragma pack`'s arguments, or a number: its length
static int pack_word(const char *s) {
    int n = 0;
    while (isalnum((unsigned char)s[n]) || s[n] == '_') n++;
    return n;
}

// `#pragma pack(...)` with its arguments in `args`, as gcc reads them: `(N)`, `()`, `(push)`,
// `(push, N)`, `(push, name, N)`, `(pop)` and `(pop, name)`. N is 1, 2, 4, 8 or 16.
static void pragma_pack(Preprocessor *pp, const char *args, Span span) {
    const char *s = skip_blanks(args), *problem = NULL;
    if (*s != '(') {
        pp_error(pp, span, "expected `(` after `#pragma pack`", "write `#pragma pack(N)`");
        return;
    }
    s = skip_blanks(s + 1);
    bool push = false, pop = false;
    InternedStr name = NULL;
    int value = -1;   // None given
    for (int item = 0; *s && *s != ')' && !problem; item++) {
        if (item > 0) {
            if (*s != ',') { problem = "expected `,` or `)`"; break; }
            s = skip_blanks(s + 1);
        }
        int len = pack_word(s);
        if (len == 0) { problem = "expected a number or a name"; break; }
        if (isdigit((unsigned char)*s)) {
            if (value >= 0) { problem = "only one alignment can be given"; break; }
            char *end;
            long v = strtol(s, &end, 0);
            if (end != s + len || (v != 1 && v != 2 && v != 4 && v != 8 && v != 16)) problem = "the alignment must be 1, 2, 4, 8 or 16";
            value = (int)v;
        } else if (item == 0 && len == 4 && memcmp(s, "push", 4) == 0) {
            push = true;
        } else if (item == 0 && len == 3 && memcmp(s, "pop", 3) == 0) {
            pop = true;
        } else if (item == 0 && len == 4 && memcmp(s, "show", 4) == 0) {
            // Only prints the value in gcc
        } else if (item == 1 && (push || pop)) {
            name = intern_slice(pp->interner, s, (size_t)len);
        } else {
            problem = "expected `push`, `pop` or a number";
        }
        s = skip_blanks(s + len);
    }
    if (!problem && *s != ')') problem = "expected `)`";
    if (!problem && pop && value >= 0) problem = "`pop` takes no alignment";
    if (problem) {
        pp_error(pp, span, "this `#pragma pack` is not understood", problem);
        return;
    }
    if (push) {
        ARENA_VEC_PUSH(pp->arena, pp->pack_stack, PackEntry) = (PackEntry){ pp->pack, name };
        if (value >= 0) pp->pack = value;
    } else if (pop) {
        PackEntry *saved = pp->pack_stack.data;
        size_t at = pp->pack_stack.len;
        while (name && at > 0 && saved[at - 1].name != name) at--;   // Back to the one pushed with that name
        if (at == 0) return;   // gcc only warns
        pp->pack = saved[at - 1].pack;
        pp->pack_stack.len = at - 1;
    } else {
        pp->pack = value > 0 ? value : 0;
    }
}

static void handle_pragma(Preprocessor *pp, Token directive) {
    size_t n;
    PPToken *toks = read_line(pp, &n);
    if (n == 1 && tok_is(toks[0].tok, "once")) {
        ARENA_VEC_PUSH(pp->arena, pp->once_files, InternedStr) = pp->files[pp->file_top].path;
        return;
    }
    if (n >= 1 && tok_is(toks[0].tok, "pack")) {
        ArenaVec text = {0};
        for (size_t i = 1; i < n; i++) {
            for (int c = 0; c < toks[i].tok.length; c++) ARENA_VEC_PUSH(pp->arena, text, char) = toks[i].tok.start[c];
            ARENA_VEC_PUSH(pp->arena, text, char) = ' ';
        }
        ARENA_VEC_PUSH(pp->arena, text, char) = '\0';
        pragma_pack(pp, text.data, directive.span);
    }
    // Every other pragma (`GCC diagnostic`, `GCC system_header`, ...) has no effect
}

static void handle_conditional(Preprocessor *pp, Token directive, const char *dir) {
    bool skipping = is_skipping(pp);
    bool is_ifdef = strcmp(dir, "ifdef") == 0, is_ifndef = strcmp(dir, "ifndef") == 0;

    if (strcmp(dir, "if") == 0 || is_ifdef || is_ifndef) {
        if (skipping) {
            skip_line(pp);
            cond_push(pp, (CondFrame){ false, false, true, false, directive.span });
            return;
        }
        bool value;
        if (strcmp(dir, "if") == 0) {
            value = eval_condition(pp, directive);
        } else if (at_line_end(pp)) {
            pp_error(pp, directive.span, pp_format(pp, "no macro name given in `#%s`", dir), "expected a name");
            value = false;
        } else {
            Token name = lexer_next_token(cur_lexer(pp));
            if (!is_ident_like(name)) {
                pp_error(pp, name.span, "macro names must be identifiers", "not an identifier");
                skip_line(pp);
            } else {
                end_directive(pp, directive);
            }
            bool defined = is_ident_like(name) && find_macro(pp, tok_name(pp, name)) != NULL;
            value = is_ifdef ? defined : !defined;
        }
        cond_push(pp, (CondFrame){ value, true, value, false, directive.span });
        return;
    }

    if (pp->cond_top < 0) {
        pp_error(pp, directive.span,
                 pp_format(pp, "`#%s` without `#if`", dir),
                 pp_format(pp, "unmatched `#%s`", dir));
        skip_line(pp);
        return;
    }
    CondFrame *f = &pp->cond_stack[pp->cond_top];

    if (strcmp(dir, "elif") == 0) {
        if (f->seen_else) {
            pp_error(pp, directive.span, "`#elif` after `#else`", "this branch can never be taken");
        }
        if (f->parent_active && !f->seen_true && !f->seen_else) {
            bool value = eval_condition(pp, directive);
            f->active = value;
            f->seen_true = value;
        } else {
            skip_line(pp);
            f->active = false;
        }
        return;
    }
    if (strcmp(dir, "else") == 0) {
        if (f->seen_else) {
            pp_error(pp, directive.span, "`#else` after `#else`", "second `#else` in this `#if`");
        }
        f->active = f->parent_active && !f->seen_true;
        f->seen_true = true;
        f->seen_else = true;
    } else {   // endif
        pp->cond_top--;
    }
    if (skipping && !f->parent_active) {
        skip_line(pp);
    } else {
        end_directive(pp, directive);
    }
}

static void handle_directive(Preprocessor *pp, Token hash) {
    if (at_line_end(pp)) return;   // The null directive: `#` alone

    Lexer *lex = cur_lexer(pp);
    Token directive = lexer_next_token(lex);
    bool skipping = is_skipping(pp);

    if (directive.type == TOKEN_NUMBER) {
        if (skipping) {
            skip_line(pp);
        } else {
            PPToken first = { .tok = directive };
            handle_line(pp, directive, &first, true);
        }
        return;
    }
    if (!is_ident_like(directive)) {
        if (!skipping) pp_error(pp, directive.span, "invalid preprocessing directive", "expected a directive name");
        skip_line(pp);
        return;
    }

    const char *dir = tok_name(pp, directive);
    if (strcmp(dir, "if") == 0 || strcmp(dir, "ifdef") == 0 || strcmp(dir, "ifndef") == 0 ||
        strcmp(dir, "elif") == 0 || strcmp(dir, "else") == 0 || strcmp(dir, "endif") == 0) {
        handle_conditional(pp, directive, dir);
        return;
    }
    if (skipping) {
        skip_line(pp);
        return;
    }

    if (strcmp(dir, "define") == 0) {
        handle_define(pp, directive);
    } else if (strcmp(dir, "undef") == 0) {
        handle_undef(pp, directive);
    } else if (strcmp(dir, "include") == 0) {
        handle_include(pp, hash, directive, false);
    } else if (strcmp(dir, "include_next") == 0) {
        handle_include(pp, hash, directive, true);
    } else if (strcmp(dir, "error") == 0) {
        pp_error(pp, directive.span, pp_format(pp, "#error %s", read_line_text(pp)), "`#error` directive");
    } else if (strcmp(dir, "warning") == 0) {
        pp_warning(pp, directive.span, pp_format(pp, "#warning %s", read_line_text(pp)), "`#warning` directive");
    } else if (strcmp(dir, "line") == 0) {
        handle_line(pp, directive, NULL, false);
    } else if (strcmp(dir, "pragma") == 0) {
        handle_pragma(pp, directive);
    } else if (strcmp(dir, "ident") == 0 || strcmp(dir, "sccs") == 0) {
        skip_line(pp);
    } else {
        pp_error(pp, directive.span, pp_format(pp, "unknown preprocessor directive `#%s`", dir),
                 "unsupported directive");
        skip_line(pp);
    }
}

// ============================================================================
// 9. Reading tokens
// ============================================================================

// The next token before macro expansion: from the queue, else from the files, where
// directives are carried out and skipped branches dropped
static PPToken pp_read(Preprocessor *pp) {
    PPToken out;
    if (pp->queue.len > 0) {
        out = ((PPToken *)pp->queue.data)[--pp->queue.len];
        return out;
    }
    while (pp->file_top >= 0) {
        PPFile *f = &pp->files[pp->file_top];
        Token t = lexer_next_token(&f->lexer);
        if (t.type == TOKEN_EOF) {
            close_file(pp);
            continue;
        }
        if (t.type == TOKEN_HASH && t.at_bol) {
            handle_directive(pp, t);
            continue;
        }
        if (is_skipping(pp)) continue;
        if (f->call_site.file) {
            t.span.expanded_from_file = f->call_site.file;
            t.span.expanded_from_start = f->call_site.start;
            t.span.expanded_from_length = f->call_site.length;
            t.span.expanded_from_line = f->call_site.line;
        }
        return (PPToken){ .tok = t };
    }
    return (PPToken){ .tok = eof_token() };
}

void pp_init(Preprocessor *pp, Arena *arena, StringInterner *interner,
             DiagEngine *diag, const char *filename, const char *source) {
    memset(pp, 0, sizeof(Preprocessor));
    pp->arena = arena;
    pp->interner = interner;
    pp->diag = diag;
    pp->file_top = -1;
    pp->cond_top = -1;
    pp->s_defined = intern_cstr(interner, "defined");
    pp->s_va_args = intern_cstr(interner, "__VA_ARGS__");

    define_builtin(pp, "__FILE__", MACRO_FILE);
    define_builtin(pp, "__LINE__", MACRO_LINE);
    define_builtin(pp, "__COUNTER__", MACRO_COUNTER);
    define_builtin(pp, "__DATE__", MACRO_DATE);
    define_builtin(pp, "__TIME__", MACRO_TIME);
    define_builtin(pp, "__has_include", MACRO_HAS_INCLUDE);
    define_builtin(pp, "__has_include_next", MACRO_HAS_INCLUDE_NEXT);
    define_builtin(pp, "__has_builtin", MACRO_HAS_BUILTIN);
    define_builtin(pp, "__has_attribute", MACRO_HAS_ATTRIBUTE);
    define_builtin(pp, "__has_feature", MACRO_HAS_FEATURE);
    define_builtin(pp, "__has_extension", MACRO_HAS_FEATURE);
    define_builtin(pp, "_Pragma", MACRO_PRAGMA);

    push_file(pp, intern_cstr(interner, filename), source, -1, false, (Span){0});
}

void pp_add_include_dir(Preprocessor *pp, const char *dir) {
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/') n--;
    ARENA_VEC_PUSH(pp->arena, pp->include_dirs, InternedStr) = intern_slice(pp->interner, dir, n);
}

static void append_command_line(Preprocessor *pp, const char *text) {
    for (; *text; text++) ARENA_VEC_PUSH(pp->arena, pp->command_line, char) = *text;
}

void pp_define(Preprocessor *pp, const char *definition) {
    const char *eq = strchr(definition, '=');
    if (eq) {
        append_command_line(pp, pp_format(pp, "#define %.*s %s\n", (int)(eq - definition), definition, eq + 1));
    } else {
        append_command_line(pp, pp_format(pp, "#define %s 1\n", definition));
    }
}

void pp_undef(Preprocessor *pp, const char *name) {
    append_command_line(pp, pp_format(pp, "#undef %s\n", name));
}

// Before the first token: the system directories go after any -I ones, and the
// predefined macros and -D/-U are read as a file ahead of the program
static void pp_start(Preprocessor *pp) {
    pp->started = true;
    pp->first_system_dir = (int)pp->include_dirs.len;
    ARENA_VEC_PUSH(pp->arena, pp->include_dirs, InternedStr) = BUILTIN_DIR;
    static const char *const system_dirs[] = {
        "/usr/local/include", "/usr/include/x86_64-linux-gnu", "/usr/include",
    };
    for (size_t i = 0; i < sizeof(system_dirs) / sizeof(system_dirs[0]); i++) {
        struct stat st;
        if (stat(system_dirs[i], &st) == 0 && S_ISDIR(st.st_mode)) {
            ARENA_VEC_PUSH(pp->arena, pp->include_dirs, InternedStr) = intern_cstr(pp->interner, system_dirs[i]);
        }
    }

    ARENA_VEC_PUSH(pp->arena, pp->command_line, char) = '\0';
    const char *text = pp_format(pp, "%s%s", PREDEFINED, (const char *)pp->command_line.data);
    push_file(pp, intern_cstr(pp->interner, "<command line>"), text, -1, false, (Span){0});
}

Token pp_next_token(Preprocessor *pp) {
    if (!pp->started) pp_start(pp);
    for (;;) {
        PPToken t = pp_read(pp);
        if (t.is_sentinel) continue;
        if (is_ident_like(t.tok) && expand_macro(pp, &t)) continue;
        return t.tok;
    }
}
