#include "ast.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// 1. TOKEN HELPERS & ERROR REPORTING
// ============================================================================

// The next token from the preprocessor, reporting (once) any lexical error on the way
static Token next_token(Parser *p) {
    for (;;) {
        Token tok = pp_next_token(p->pp);
        if (tok.type != TOKEN_ERROR && tok.type != TOKEN_OTHER) return tok;

        if (!p->panic_mode) {
            p->panic_mode = true;
            p->had_error = true;
            if (tok.type == TOKEN_OTHER) {
                char msg[64];
                snprintf(msg, sizeof(msg), "stray `%.*s` in program", tok.length, tok.start);
                diag_emit(p->diag, DIAG_ERROR, tok.span, msg, "unexpected character");
            } else {
                diag_emit(p->diag, DIAG_ERROR, tok.span, tok.start, "lexical error");
            }
        }
    }
}

static void advance(Parser *p) {
    p->tokens_consumed++;
    if (p->current.type == TOKEN_VOLATILE || (p->current.length == 12 && p->current.start[0] == '_' &&
                                              memcmp(p->current.start, "__volatile__", 12) == 0)) p->has_volatile = true;
    p->previous = p->current;
    if (p->has_next) {
        p->current = p->next;
        p->has_next = false;
    } else {
        p->current = next_token(p);
    }
}

// The token after p->current
static const Token *peek(Parser *p) {
    if (!p->has_next) {
        p->next = next_token(p);
        p->has_next = true;
    }
    return &p->next;
}

static bool check(const Parser *p, TokenType type) {
    return p->current.type == type;
}

static bool match(Parser *p, TokenType type) {
    if (!check(p, type)) return false;
    advance(p);
    return true;
}

static void parser_error_at(Parser *p, Token tok, const char *msg, const char *label) {
    // After a nesting error the rest of the input is skipped: every enclosing rule
    // would otherwise report its missing `)` or `}`.
    if (p->panic_mode || p->too_deep) return;
    p->panic_mode = true;
    p->had_error = true;
    diag_emit(p->diag, DIAG_ERROR, tok.span, msg, label);
}

// An error in what was read, at `span`: parsing goes on as usual
static void parser_error_at_span(Parser *p, Span span, const char *msg, const char *label) {
    if (p->too_deep) return;
    p->had_error = true;
    diag_emit(p->diag, DIAG_ERROR, span, msg, label);
}

static bool consume(Parser *p, TokenType type, const char *msg, const char *label) {
    if (check(p, type)) {
        advance(p);
        return true;
    }
    parser_error_at(p, p->current, msg, label);
    return false;
}

static void synchronize(Parser *p) {
    p->panic_mode = false;
    while (!check(p, TOKEN_EOF)) {
        if (p->previous.type == TOKEN_SEMICOLON) return;
        switch (p->current.type) {
            case TOKEN_STRUCT:
            case TOKEN_UNION:
            case TOKEN_ENUM:
            case TOKEN_TYPEDEF:
            case TOKEN_EXTERN:
            case TOKEN_STATIC:
            case TOKEN_INT:
            case TOKEN_CHAR_KW:
            case TOKEN_BOOL:
            case TOKEN_SHORT:
            case TOKEN_LONG:
            case TOKEN_SIGNED:
            case TOKEN_UNSIGNED:
            case TOKEN_VOID:
            case TOKEN_FLOAT:
            case TOKEN_DOUBLE:
            case TOKEN_IF:
            case TOKEN_WHILE:
            case TOKEN_DO:
            case TOKEN_FOR:
            case TOKEN_SWITCH:
            case TOKEN_BREAK:
            case TOKEN_CONTINUE:
            case TOKEN_RETURN:
                return;
            default:
                break;
        }
        advance(p);
    }
}

// End of one iteration of a loop that parses a list (declarations, statements, fields):
// resynchronize after an error, and skip a token if the iteration consumed none, so a
// token that no rule can start with cannot make the loop spin forever.
static void ensure_progress(Parser *p, unsigned long before) {
    if (p->panic_mode) synchronize(p);
    if (p->tokens_consumed == before && !check(p, TOKEN_EOF)) advance(p);
}

// Input nested past PARSER_MAX_NESTING: report it once and stop parsing. Skipping to
// the end unwinds every rule at once, without each one reporting its own error.
static void nesting_error(Parser *p, Span span) {
    if (p->too_deep) return;
    char msg[128];
    snprintf(msg, sizeof(msg), "code is nested too deeply (the limit is %d levels)",
             PARSER_MAX_NESTING);
    diag_emit(p->diag, DIAG_ERROR, span, msg, "nesting limit reached here");
    p->had_error = true;
    p->too_deep = true;
    p->panic_mode = true;
    while (!check(p, TOKEN_EOF)) advance(p);
}

// Bracket a recursive rule; false means the limit was hit and the rule must not recurse
static bool enter_nesting(Parser *p) {
    if (++p->nesting > PARSER_MAX_NESTING) nesting_error(p, p->current.span);
    return !p->too_deep;
}

static void leave_nesting(Parser *p) {
    p->nesting--;
}

void parser_init(Parser *p, Preprocessor *pp, Arena *arena,
                 StringInterner *interner, DiagEngine *diag) {
    memset(p, 0, sizeof(Parser));
    p->pp = pp;
    p->arena = arena;
    p->interner = interner;
    p->diag = diag;
    // `va_list` is built in (see typeck), so `#include <stdarg.h>` is not required
    ARENA_VEC_PUSH(arena, p->typedefs, TypedefName) = (TypedefName){ intern_slice(interner, "va_list", 7), false };
    ARENA_VEC_PUSH(arena, p->typedefs, TypedefName) = (TypedefName){ intern_cstr(interner, "__builtin_va_list"), false };
    // gcc's names for `__int128`, which glibc's <bits/link.h> uses
    ARENA_VEC_PUSH(arena, p->typedefs, TypedefName) = (TypedefName){ intern_cstr(interner, "__int128_t"), false };
    ARENA_VEC_PUSH(arena, p->typedefs, TypedefName) = (TypedefName){ intern_cstr(interner, "__uint128_t"), false };
    advance(p);
}

// ============================================================================
// 2. DECLARATION SPECIFIERS & DECLARATORS
// ============================================================================

static bool is_typedef_name(const Parser *p, Token tok) {
    if (tok.type != TOKEN_IDENTIFIER) return false;
    InternedStr name = intern_slice(p->interner, tok.start, (size_t)tok.length);
    const TypedefName *names = p->typedefs.data;
    for (size_t i = p->typedefs.len; i-- > 0;) {   // The innermost declaration counts
        if (names[i].name == name) return !names[i].hidden;
    }
    return false;
}

// `name` is declared in the current block: as a typedef, or as something else, which hides
// a typedef of that name until the block ends
static void declare_ordinary_name(Parser *p, InternedStr name, bool is_typedef) {
    if (!name) return;
    if (!is_typedef) {
        const TypedefName *names = p->typedefs.data;
        size_t i = p->typedefs.len;
        while (i > 0 && names[i - 1].name != name) i--;
        if (i == 0 || names[i - 1].hidden) return;   // Hides nothing
    }
    ARENA_VEC_PUSH(p->arena, p->typedefs, TypedefName) = (TypedefName){ name, !is_typedef };
}

static bool token_is(Token tok, const char *word) {
    size_t len = strlen(word);
    return tok.type == TOKEN_IDENTIFIER && (size_t)tok.length == len &&
           memcmp(tok.start, word, len) == 0;
}

// GNU and C99 words that change nothing this compiler models: `restrict` (no aliasing
// optimizations), `inline` (every function is emitted out of line), `__extension__`
// (no pedantic warnings). For `volatile` see AstDecl.func.has_volatile.
static bool is_ignored_word(Token tok) {
    if (tok.type == TOKEN_VOLATILE || token_is(tok, "__volatile__")) return true;
    static const char *const words[] = {
        "restrict", "__restrict", "__restrict__", "__extension__",
        "inline", "__inline", "__inline__"
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (token_is(tok, words[i])) return true;
    }
    return false;
}

static bool is_typeof(Token tok) {
    return token_is(tok, "__typeof__") || token_is(tok, "__typeof") || token_is(tok, "typeof");
}

// `__extension__` in front of an expression, which may be in parentheses: `(__extension__ ({ ... }))`
static void skip_extension(Parser *p) {
    while (token_is(p->current, "__extension__")) advance(p);
}

static bool is_attribute_start(Token tok) {
    return token_is(tok, "__attribute__") || token_is(tok, "__attribute");
}

// `[[deprecated]]`: a C23 attribute
static bool is_std_attribute_start(Parser *p) {
    return check(p, TOKEN_LBRACKET) && peek(p)->type == TOKEN_LBRACKET;
}

static bool is_thread_word(Token tok) {
    return token_is(tok, "__thread") || token_is(tok, "_Thread_local") || token_is(tok, "thread_local");
}

static bool is_alignas(Token tok) {
    return token_is(tok, "_Alignas") || token_is(tok, "alignas");
}

static bool is_alignof(Token tok) {
    return token_is(tok, "_Alignof") || token_is(tok, "alignof") || token_is(tok, "__alignof__") ||
           token_is(tok, "__alignof");
}

// The attributes that change how a type is laid out or passed, other than `packed` and
// `aligned`. They are refused, not silently ignored.
static const char *unsupported_attribute(Token name) {
    static const char *const names[] = {
        "ms_struct", "scalar_storage_order", "ms_abi"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char alternate[40];
        snprintf(alternate, sizeof(alternate), "__%s__", names[i]);
        if (token_is(name, names[i]) || token_is(name, alternate)) return names[i];
    }
    return NULL;
}

static AstExpr *parse_constant_operand(Parser *p);
static bool is_static_assert(Token tok);
static void parse_static_assert(Parser *p);

// `mode(HI)`: the type it is on becomes the integer or floating type of that machine mode,
// or a vector of them (`V4SF`: four `float`s)
static void parse_mode(Parser *p, Token name) {
    if (!consume(p, TOKEN_LPAREN, "expected `(` after `mode`", "expected `(`")) return;
    Token word = p->current;
    if (!consume(p, TOKEN_IDENTIFIER, "expected a machine mode such as `SI`", "expected a mode")) return;
    char mode[32];
    int len = word.length;
    const char *s = word.start;
    if (len > 4 && s[0] == '_' && s[1] == '_' && s[len - 1] == '_' && s[len - 2] == '_') { s += 2; len -= 4; }
    snprintf(mode, sizeof(mode), "%.*s", len < 31 ? len : 31, s);
    static const struct { const char *name; int mode; } modes[] = {
        { "QI", 1 }, { "byte", 1 }, { "HI", 2 }, { "SI", 4 }, { "DI", 8 }, { "word", 8 }, { "pointer", 8 },
        { "unwind_word", 8 }, { "TI", 16 }, { "SF", -4 }, { "DF", -8 }, { "TF", -16 },
    };
    // `V4SF`: a count, then the mode of each element
    const char *scalar = mode;
    int count = 0;
    if (mode[0] == 'V' && mode[1] >= '1' && mode[1] <= '9') {
        for (scalar = mode + 1; *scalar >= '0' && *scalar <= '9'; scalar++) count = count * 10 + (*scalar - '0');
    }
    int found = 0;
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        if (strcmp(scalar, modes[i].name) == 0) found = modes[i].mode;
    }
    if (!found || (count && (count > 64 || (count & (count - 1)) || found == 16 || found == -16))) {
        char msg[96];
        snprintf(msg, sizeof(msg), "`__attribute__((mode(%s)))` is not supported", mode);
        parser_error_at(p, word, msg, "unknown or unsupported mode");
        found = 0;
    }
    (void)name;
    p->mode.size = found < 0 ? -found : found;
    p->mode.is_float = found < 0;
    p->mode.count = found ? count : 0;
    consume(p, TOKEN_RPAREN, "expected `)` after the mode", "expected `)`");
}

static bool has_mode(const AstModeAttr *m) {
    return m->size || m->vector_size;
}

// `type` with the `mode` and `vector_size` attributes read with it, if any: from
// `specs_mode`, or after its declarator
static AstType *with_mode(Parser *p, AstType *type, AstModeAttr specs_mode) {
    AstModeAttr mode = has_mode(&p->mode) ? p->mode : specs_mode;
    p->mode = (AstModeAttr){0};
    if (!has_mode(&mode)) return type;
    AstType *t = ARENA_NEW(p->arena, AstType);
    t->kind = TYPE_MODE;
    t->mode.base = type;
    t->mode.attr = mode;
    return t;
}

// One attribute inside `__attribute__((...))`. `packed` and `aligned` are added to
// The string of `section("name")` or `alias("target")`: a name the assembler takes as it is
static InternedStr parse_symbol_attribute(Parser *p, bool is_section) {
    const char *what = is_section ? "section" : "alias";
    char msg[128];
    snprintf(msg, sizeof(msg), "expected `(` after `%s`", what);
    if (!consume(p, TOKEN_LPAREN, msg, "expected `(`")) return NULL;
    char buf[256];
    size_t len = 0;
    bool fits = true;
    if (!check(p, TOKEN_STRING)) {
        snprintf(msg, sizeof(msg), "`%s` takes a string literal", what);
        parser_error_at(p, p->current, msg, is_section ? "expected the section's name" : "expected the target's name");
    }
    Token first = p->current;
    while (check(p, TOKEN_STRING)) {   // Adjacent literals are joined, as in C
        for (int i = 1; i + 1 < p->current.length; i++) {
            if (len + 1 < sizeof(buf)) buf[len++] = p->current.start[i];
            else fits = false;
        }
        advance(p);
    }
    buf[len] = '\0';
    snprintf(msg, sizeof(msg), "expected `)` after the %s", is_section ? "section's name" : "alias target");
    consume(p, TOKEN_RPAREN, msg, "expected `)`");
    // Letters, digits and `_ . $`, and `-` in a section: what the assembler reads as a name
    bool valid = len > 0 && fits;
    for (size_t i = 0; i < len && valid; i++) {
        char c = buf[i];
        valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                c == '$' || (is_section && c == '-');
    }
    if (!valid && first.type == TOKEN_STRING) {
        snprintf(msg, sizeof(msg), "`%s` needs a name of letters, digits, `_`, `.`%s and `$`", what,
                 is_section ? ", `-`" : "");
        parser_error_at(p, first, msg, len == 0 ? "empty name" : "not a name the assembler takes");
        return NULL;
    }
    return valid ? intern_slice(p->interner, buf, len) : NULL;
}

// `attrs`; the others only give hints to gcc (`nonnull`, `format`, `nothrow`, ...).
static void parse_attribute(Parser *p, AstAttr **attrs) {
    Token name = p->current;
    advance(p);
    bool is_packed = token_is(name, "packed") || token_is(name, "__packed__");
    if (is_packed || token_is(name, "aligned") || token_is(name, "__aligned__")) {
        AstAttr *attr = ARENA_NEW(p->arena, AstAttr);
        attr->is_packed = is_packed;
        attr->span = name.span;
        attr->next = *attrs;
        *attrs = attr;
        if (!is_packed && match(p, TOKEN_LPAREN)) {
            attr->align = parse_constant_operand(p);
            consume(p, TOKEN_RPAREN, "expected `)` after the alignment", "expected `)`");
        }
        return;
    }
    if (token_is(name, "noreturn") || token_is(name, "__noreturn__")) p->is_noreturn = true;
    if (token_is(name, "transparent_union") || token_is(name, "__transparent_union__")) p->saw_transparent = true;
    bool is_ctor = token_is(name, "constructor") || token_is(name, "__constructor__");
    if (is_ctor || token_is(name, "destructor") || token_is(name, "__destructor__")) {
        AstExpr *priority = NULL;
        if (match(p, TOKEN_LPAREN)) {
            priority = parse_constant_operand(p);
            consume(p, TOKEN_RPAREN, "expected `)` after the priority", "expected `)`");
        }
        if (is_ctor) {
            p->init_attrs.is_constructor = true;
            if (priority) p->init_attrs.ctor_priority = priority;
        } else {
            p->init_attrs.is_destructor = true;
            if (priority) p->init_attrs.dtor_priority = priority;
        }
        return;
    }
    if (token_is(name, "weak") || token_is(name, "__weak__")) {
        p->init_attrs.is_weak = true;
        return;
    }
    bool is_section = token_is(name, "section") || token_is(name, "__section__");
    if (is_section || token_is(name, "alias") || token_is(name, "__alias__")) {
        InternedStr arg = parse_symbol_attribute(p, is_section);
        if (is_section) {
            p->init_attrs.section = arg;
            p->init_attrs.section_span = name.span;
        } else {
            p->init_attrs.alias = arg;
            p->init_attrs.alias_span = name.span;
        }
        return;
    }
    if ((token_is(name, "cleanup") || token_is(name, "__cleanup__"))) {
        parser_error_at(p, name, "`__attribute__((cleanup))` is not supported",
                        "its function would not be called at the end of the scope");
    }
    if (token_is(name, "mode") || token_is(name, "__mode__")) {
        parse_mode(p, name);
        return;
    }
    if (token_is(name, "vector_size") || token_is(name, "__vector_size__")) {
        if (consume(p, TOKEN_LPAREN, "expected `(` after `vector_size`", "expected `(`")) {
            p->mode.vector_size = parse_constant_operand(p);
            consume(p, TOKEN_RPAREN, "expected `)` after the size", "expected `)`");
        }
        return;
    }
    const char *unsupported = unsupported_attribute(name);
    if (unsupported) {
        char msg[96];
        snprintf(msg, sizeof(msg), "`__attribute__((%s))` is not supported", unsupported);
        parser_error_at(p, name, msg, "it changes how a type is laid out or passed");
    }
    if (!match(p, TOKEN_LPAREN)) return;
    for (int depth = 1; depth > 0 && !check(p, TOKEN_EOF); advance(p)) {
        if (check(p, TOKEN_LPAREN)) depth++;
        if (check(p, TOKEN_RPAREN)) depth--;
    }
}

// `[[a, gnu::b(1), c]]`, after its `[[`: `gnu::` ones mean what they do in `__attribute__`,
// `noreturn` too, and the others give hints (`deprecated`, `nodiscard`, `fallthrough`, ...)
static void parse_std_attributes(Parser *p, AstAttr **attrs) {
    while (!check(p, TOKEN_RBRACKET) && !check(p, TOKEN_EOF)) {
        if (match(p, TOKEN_COMMA)) continue;
        Token name = p->current;
        if (name.type != TOKEN_IDENTIFIER) {
            parser_error_at(p, name, "expected an attribute name", "expected a name");
            return;
        }
        advance(p);
        if (check(p, TOKEN_COLON) && peek(p)->type == TOKEN_COLON) {   // `vendor::name`
            advance(p);
            advance(p);
            bool gnu = token_is(name, "gnu") || token_is(name, "__gnu__");
            if (gnu && check(p, TOKEN_IDENTIFIER)) {
                parse_attribute(p, attrs);
                continue;
            }
            if (!match(p, TOKEN_IDENTIFIER)) {
                parser_error_at(p, p->current, "expected an attribute name after `::`", "expected a name");
                return;
            }
        } else if (token_is(name, "noreturn") || token_is(name, "_Noreturn") || token_is(name, "__noreturn__")) {
            p->is_noreturn = true;
        }
        if (!match(p, TOKEN_LPAREN)) continue;
        for (int depth = 1; depth > 0 && !check(p, TOKEN_EOF); advance(p)) {
            if (check(p, TOKEN_LPAREN)) depth++;
            if (check(p, TOKEN_RPAREN)) depth--;
        }
    }
    if (consume(p, TOKEN_RBRACKET, "expected `]]` after an attribute", "expected `]`")) {
        consume(p, TOKEN_RBRACKET, "expected `]]` after an attribute", "expected `]`");
    }
}

static AstExpr *parse_alignof(Parser *p, Token tok);
static bool is_type_start(const Parser *p);

// `_Alignas(N)` or `_Alignas(T)`, which asks for the alignment of T, as `aligned`
static void parse_alignas(Parser *p, AstAttr **attrs) {
    Token tok = p->current;
    advance(p);
    AstAttr *attr = ARENA_NEW(p->arena, AstAttr);
    attr->is_alignas = true;
    attr->span = tok.span;
    attr->next = *attrs;
    *attrs = attr;
    if (!check(p, TOKEN_LPAREN)) {
        parser_error_at(p, p->current, "expected `(` after `_Alignas`", "expected `(`");
        return;
    }
    attr->align = parse_alignof(p, tok);   // A constant, or `_Alignof(T)`
}

// Parses any `__attribute__((...))`s and `[[...]]`s here
static void parse_attributes(Parser *p, AstAttr **attrs) {
    while (is_attribute_start(p->current) || is_std_attribute_start(p)) {
        if (check(p, TOKEN_LBRACKET)) {
            advance(p);
            advance(p);
            parse_std_attributes(p, attrs);
            continue;
        }
        advance(p);
        if (!consume(p, TOKEN_LPAREN, "expected `((` after `__attribute__`", "expected `(`") ||
            !consume(p, TOKEN_LPAREN, "expected `((` after `__attribute__`", "expected `(`")) {
            return;
        }
        while (!check(p, TOKEN_RPAREN) && !check(p, TOKEN_EOF)) {   // Any may be empty: `((, a,))`
            if (match(p, TOKEN_COMMA)) continue;
            parse_attribute(p, attrs);
            if (!check(p, TOKEN_COMMA) && !check(p, TOKEN_RPAREN)) break;
        }
        if (!consume(p, TOKEN_RPAREN, "expected `))` after an attribute", "expected `)`") ||
            !consume(p, TOKEN_RPAREN, "expected `))` after an attribute", "expected `)`")) {
            return;
        }
    }
}

// Warns about attributes that mean nothing where they are, which gcc ignores as well.
// `packed_only`: `aligned` does work there.
static void warn_ignored_attributes(Parser *p, const AstAttr *attrs, bool packed_only, const char *label) {
    for (; attrs; attrs = attrs->next) {
        if (packed_only && !attrs->is_packed) continue;
        diag_emit(p->diag, DIAG_WARNING, attrs->span,
                  attrs->is_packed ? "`packed` has no effect here" : "`aligned` has no effect here", label);
    }
}

#define PACKED_PLACEMENT "to pack a struct, write it right after the struct's `}`"

// For places where `aligned` would change something, but is not supported
static void refuse_aligned(Parser *p, const AstAttr *attrs, const char *where) {
    warn_ignored_attributes(p, attrs, true, PACKED_PLACEMENT);
    for (; attrs; attrs = attrs->next) {
        if (attrs->is_packed) continue;
        char msg[96];
        snprintf(msg, sizeof(msg), "`aligned` is not supported on %s", where);
        diag_emit(p->diag, DIAG_ERROR, attrs->span, msg, "remove it");
        p->had_error = true;
    }
}

// Parses attributes where neither `packed` nor `aligned` can be honored
static void skip_attributes(Parser *p, const char *where) {
    AstAttr *attrs = NULL;
    parse_attributes(p, &attrs);
    refuse_aligned(p, attrs, where);
}

// `__asm__("name")` after a declarator: the symbol to use instead of the C name. glibc
// uses it to pick the C23 versions of the `scanf` family, for example.
static InternedStr parse_asm_label(Parser *p) {
    if (!token_is(p->current, "__asm__") && !token_is(p->current, "__asm") &&
        !token_is(p->current, "asm")) {
        return NULL;
    }
    advance(p);
    consume(p, TOKEN_LPAREN, "expected `(` after `__asm__`", "expected `(`");
    char buf[256];
    size_t len = 0;
    if (!check(p, TOKEN_STRING)) {
        parser_error_at(p, p->current, "expected a string literal in `__asm__(...)`", "expected a symbol name");
    }
    while (check(p, TOKEN_STRING)) {   // Adjacent literals are concatenated, as in C
        for (int i = 1; i + 1 < p->current.length && len + 1 < sizeof(buf); i++) {
            buf[len++] = p->current.start[i];
        }
        advance(p);
    }
    buf[len] = '\0';
    consume(p, TOKEN_RPAREN, "expected `)` after the `__asm__` label", "expected `)`");
    return len > 0 ? intern_slice(p->interner, buf, len) : NULL;
}

static bool is_float128_word(Token tok) {
    return token_is(tok, "__float128") || token_is(tok, "_Float128");
}

static bool is_complex_word(Token tok) {
    return token_is(tok, "_Complex") || token_is(tok, "__complex__");
}

static bool is_type_start(const Parser *p) {
    switch (p->current.type) {
        case TOKEN_CONST:
        case TOKEN_VOLATILE:
        case TOKEN_VOID:
        case TOKEN_CHAR_KW:
        case TOKEN_BOOL:
        case TOKEN_SHORT:
        case TOKEN_INT:
        case TOKEN_LONG:
        case TOKEN_SIGNED:
        case TOKEN_UNSIGNED:
        case TOKEN_FLOAT:
        case TOKEN_DOUBLE:
        case TOKEN_STRUCT:
        case TOKEN_UNION:
        case TOKEN_ENUM:
            return true;
        case TOKEN_IDENTIFIER:
            return is_typedef_name(p, p->current) || is_ignored_word(p->current) || is_typeof(p->current) ||
                   token_is(p->current, "_Atomic") || is_complex_word(p->current) || is_float128_word(p->current) ||
                   token_is(p->current, "__int128") ||
                   is_attribute_start(p->current) || is_alignas(p->current) || is_thread_word(p->current);
        case TOKEN_LBRACKET:
            return is_std_attribute_start((Parser *)p);   // Only reads ahead
        default:
            return false;
    }
}

// The start of a declaration: a type, or a storage class
static bool is_decl_start(const Parser *p) {
    switch (p->current.type) {
        case TOKEN_TYPEDEF:
        case TOKEN_EXTERN:
        case TOKEN_STATIC:
        case TOKEN_AUTO:
        case TOKEN_REGISTER:
            return true;
        default:
            return is_type_start(p);
    }
}

// The words of one type specifier, which C lets appear in any order
// (`unsigned long int`, `long unsigned`, `int const`)
typedef struct {
    int n_signed, n_unsigned, n_short, n_long, n_int, n_char, n_float, n_double, n_void, n_bool, n_int128;
    int n_other;        // `struct T` or a typedef name, which take no other words
    Token first;        // For diagnostics
} TypeSpecWords;

// Builds the base type that the words in `w` name, or reports why they name none
static bool type_from_words(Parser *p, const TypeSpecWords *w, AstType *type) {
    int sign = w->n_signed + w->n_unsigned;
    int ints = w->n_short + w->n_long + w->n_int + w->n_char;
    type->is_unsigned = w->n_unsigned > 0;
    type->is_twin = w->n_long > 1 || (w->n_char && w->n_signed);

    const char *bad = NULL;
    if (w->n_signed > 1 || w->n_unsigned > 1 || w->n_int > 1 || w->n_char > 1 ||
        w->n_short > 1 || w->n_long > 2 || w->n_float > 1 || w->n_double > 1 || w->n_void > 1 || w->n_bool > 1 ||
        w->n_int128 > 1) {
        bad = "duplicate type specifier";
    } else if (w->n_signed && w->n_unsigned) {
        bad = "a type cannot be both `signed` and `unsigned`";
    } else if (w->n_double && w->n_long > 1) {
        bad = "`long long double` is not a type";
    } else if (w->n_other + w->n_void + w->n_bool + w->n_float + w->n_double > 1 ||
               ((w->n_other || w->n_void || w->n_bool || w->n_float) && (sign || ints)) ||
               (w->n_double && (sign || w->n_short || w->n_int || w->n_char))) {
        bad = "these type specifiers cannot be combined";
    } else if (w->n_int128 && (ints || w->n_other || w->n_void || w->n_bool || w->n_float || w->n_double)) {
        bad = "only `signed` and `unsigned` can be combined with `__int128`";
    } else if (w->n_char && (w->n_short || w->n_long || w->n_int)) {
        bad = "`char` cannot be combined with `short`, `long` or `int`";
    } else if (w->n_short && w->n_long) {
        bad = "a type cannot be both `short` and `long`";
    }
    if (bad) {
        parser_error_at(p, w->first, bad, "invalid type");
        type->kind = TYPE_INT;
        return false;
    }

    if (w->n_void)        type->kind = TYPE_VOID;
    else if (w->n_bool)   type->kind = TYPE_BOOL;
    else if (w->n_int128) type->kind = TYPE_INT128;
    else if (w->n_float)  type->kind = TYPE_FLOAT;
    else if (w->n_double) type->kind = w->n_long ? TYPE_LONG_DOUBLE : TYPE_DOUBLE;
    else if (w->n_char)   type->kind = TYPE_CHAR;
    else if (w->n_short)  type->kind = TYPE_SHORT;
    else if (w->n_long)   type->kind = TYPE_LONG;   // `long long` is the same 64-bit type
    else                  type->kind = TYPE_INT;    // `int`, `signed`, `unsigned`
    return true;
}

// What a declaration says before its declarators: `static const unsigned long`
typedef struct {
    AstType *type;
    AstStorage storage;
    bool is_typedef;
    Token storage_tok;  // The storage class or `typedef`, for diagnostics
    AstAttr *attrs;     // They apply to every name declared
    bool only_attributes;   // `__attribute__((fallthrough));` declares nothing
    AstModeAttr mode;   // From `mode` and `vector_size` attributes among them, see Parser.mode
    bool is_thread_local;   // `__thread`, `_Thread_local` or `thread_local`
    Token thread_tok;
} DeclSpecs;

typedef enum {
    DECLARATOR_NAMED,     // Declares a name: `*p`, `a[3]`, `(*fp)(int)`
    DECLARATOR_ABSTRACT,  // A type name, as in casts and `sizeof`: `*`, `[3]`, `(*)(int)`
    DECLARATOR_EITHER     // Parameters: the name is optional
} DeclaratorMode;

typedef struct {
    InternedStr name;   // NULL when the declarator has none
    Span span;
} DeclName;

static AstType *parse_declarator(Parser *p, AstType *base, DeclName *out, DeclaratorMode mode);
static void parse_decl_specs(Parser *p, DeclSpecs *specs);
static void parse_typeof(Parser *p, AstType *type);
static AstType *parse_type(Parser *p);

// Anonymous structs get a made-up tag that no source tag can equal
static bool is_anonymous_tag(InternedStr tag) {
    return tag && tag[0] == '(';
}

// `struct T`, `union T`, or a definition `struct T { ... }` / `struct { ... }`, which
// goes into p->pending as its own declaration
static void parse_struct_or_union(Parser *p, AstType *type) {
    bool is_union = check(p, TOKEN_UNION);
    const char *kw = is_union ? "union" : "struct";
    Span span = p->current.span;
    advance(p);
    AstAttr *attrs = NULL;
    bool outer_transparent = p->saw_transparent;   // Of a typedef this union is in
    p->saw_transparent = false;
    parse_attributes(p, &attrs);

    InternedStr tag = NULL;
    if (match(p, TOKEN_IDENTIFIER)) {
        tag = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        span = p->previous.span;
    }
    type->kind = TYPE_STRUCT;
    type->is_union = is_union;

    if (!match(p, TOKEN_LBRACE)) {
        if (!tag) {
            char msg[96];
            snprintf(msg, sizeof(msg), "expected a tag name or `{` after `%s`", kw);
            parser_error_at(p, p->current, msg, "expected identifier or `{`");
            type->kind = TYPE_INT;
        }
        warn_ignored_attributes(p, attrs, false, "it belongs on the definition of the type");
        if (p->saw_transparent) {
            parser_error_at(p, p->previous, "`transparent_union` belongs on the definition of the union",
                            "after its `}`, or after the name of a typedef");
        }
        p->saw_transparent = outer_transparent;
        type->struct_name = tag;
        return;
    }

    bool anonymous = tag == NULL;
    if (anonymous) {
        char name[64];
        snprintf(name, sizeof(name), "(anonymous %s #%d)", kw, ++p->anon_count);
        tag = intern_cstr(p->interner, name);
    }
    type->struct_name = tag;

    ArenaVec fields = {0};
    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        Token start = p->current;
        if (is_static_assert(p->current)) {
            parse_static_assert(p);
            ensure_progress(p, before);
            continue;
        }
        DeclSpecs fs;
        parse_decl_specs(p, &fs);
        if (fs.storage != STORAGE_NONE || fs.is_typedef) {
            parser_error_at(p, fs.storage_tok, "a struct member cannot have a storage class",
                            "not allowed here");
        }
        if (match(p, TOKEN_SEMICOLON)) {
            // `struct { union { ... }; };`: a C11 anonymous member
            if (fs.type->kind == TYPE_STRUCT && is_anonymous_tag(fs.type->struct_name)) {
                ARENA_VEC_PUSH(p->arena, fields, AstField) = (AstField){
                    .type = fs.type, .span = start.span, .attrs = fs.attrs
                };
            } else {
                parser_error_at(p, p->previous, "expected a member name", "expected identifier");
            }
            ensure_progress(p, before);
            continue;
        }
        do {
            DeclName name = { .span = p->current.span };
            AstType *ftype = fs.type;
            if (!check(p, TOKEN_COLON)) {   // `int : 3;` is an unnamed bit-field
                ftype = parse_declarator(p, fs.type, &name, DECLARATOR_NAMED);
            }
            AstExpr *width = NULL;
            if (match(p, TOKEN_COLON)) width = parse_constant_operand(p);
            AstAttr *field_attrs = fs.attrs;
            parse_attributes(p, &field_attrs);
            ftype = with_mode(p, ftype, fs.mode);
            ARENA_VEC_PUSH(p->arena, fields, AstField) = (AstField){
                ftype, name.name, name.span, width, field_attrs
            };
        } while (match(p, TOKEN_COMMA));
        consume(p, TOKEN_SEMICOLON, "expected `;` after struct field", "expected `;`");
        ensure_progress(p, before);
    }
    int pack = pp_pack(p->pp);   // In gcc, the one at the `}` counts for all members
    consume(p, TOKEN_RBRACE, is_union ? "expected `}` after union members" : "expected `}` after struct fields",
            "expected `}`");
    parse_attributes(p, &attrs);

    AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
    decl->kind = DECL_STRUCT;
    decl->name = tag;
    decl->span = span;
    decl->struct_decl.fields = fields.data;
    decl->struct_decl.field_count = (int)fields.len;
    decl->struct_decl.is_union = is_union;
    decl->struct_decl.is_anonymous = anonymous;
    decl->struct_decl.attrs = attrs;
    decl->struct_decl.pack = pack;
    decl->struct_decl.is_transparent = p->saw_transparent;
    p->saw_transparent = outer_transparent;
    ARENA_VEC_PUSH(p->arena, p->pending, AstDecl *) = decl;
}

// Storage class, qualifiers and type specifier, in any order: `static const char`,
// `unsigned long extern`. Storage classes are accepted here and checked by the caller.
static AstEnum *find_enum_tag(Parser *p, InternedStr tag, size_t from) {
    AstEnum **tags = p->enum_tags.data;
    for (size_t i = p->enum_tags.len; i-- > from;) {
        if (tags[i]->tag == tag) return tags[i];
    }
    return NULL;
}

// `enum T`, or a definition `enum T { A, B = 4, C }`, whose tag may be left out
static void parse_enum(Parser *p, AstType *type) {
    Span span = p->current.span;
    advance(p);
    AstAttr *attrs = NULL;
    parse_attributes(p, &attrs);
    InternedStr tag = NULL;
    if (match(p, TOKEN_IDENTIFIER)) {
        tag = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        span = p->previous.span;
    }

    bool is_definition = match(p, TOKEN_LBRACE);
    if (!tag && !is_definition) {
        parser_error_at(p, p->current, "expected a tag name or `{` after `enum`", "expected identifier or `{`");
        type->kind = TYPE_INT;
        return;
    }
    // A definition declares its tag in this block; a use finds it in any enclosing one
    AstEnum *def = tag ? find_enum_tag(p, tag, is_definition ? p->enum_scope : 0) : NULL;
    if (def && is_definition && def->is_defined) {
        char msg[128];
        snprintf(msg, sizeof(msg), "redefinition of `enum %s`", tag);
        diag_emit(p->diag, DIAG_ERROR, span, msg, "redefined here");
        p->had_error = true;
        def = NULL;
    }
    if (!def && !is_definition) {
        char msg[128];
        snprintf(msg, sizeof(msg), "`enum %s` is used without a definition before it", tag);
        diag_emit(p->diag, DIAG_ERROR, span, msg, "its values are not known here");
        p->had_error = true;
        type->kind = TYPE_INT;
        return;
    }
    if (!def) {
        def = ARENA_NEW(p->arena, AstEnum);
        def->tag = tag;
        def->span = span;
        if (tag) ARENA_VEC_PUSH(p->arena, p->enum_tags, AstEnum *) = def;
    }
    type->kind = TYPE_ENUM;
    type->enum_def = def;
    if (!is_definition) {
        warn_ignored_attributes(p, attrs, false, "it belongs on the definition of the type");
        return;
    }

    def->is_defined = true;
    def->span = span;
    ArenaVec items = {0};
    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        if (!check(p, TOKEN_IDENTIFIER)) {
            parser_error_at(p, p->current, "expected an enumerator name", "expected identifier");
            break;
        }
        AstEnumerator item = { .span = p->current.span };
        item.name = intern_slice(p->interner, p->current.start, (size_t)p->current.length);
        advance(p);
        skip_attributes(p, "an enumerator");
        if (match(p, TOKEN_EQUAL)) item.value = parse_constant_operand(p);
        ARENA_VEC_PUSH(p->arena, items, AstEnumerator) = item;
        if (!match(p, TOKEN_COMMA)) break;   // A comma may follow the last one
    }
    if (items.len == 0 && check(p, TOKEN_RBRACE)) {
        parser_error_at(p, p->current, "an enum needs at least one enumerator", "nothing declared here");
    }
    consume(p, TOKEN_RBRACE, "expected `,` or `}` after an enumerator", "expected `}`");
    parse_attributes(p, &attrs);
    for (AstAttr *attr = attrs; attr; attr = attr->next) {
        if (attr->is_packed) {
            def->is_packed = true;
            continue;
        }
        diag_emit(p->diag, DIAG_ERROR, attr->span, "`aligned` is not supported on an enum", "remove it");
        p->had_error = true;
    }
    def->items = items.data;
    def->count = (int)items.len;

    AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
    decl->kind = DECL_ENUM;
    decl->name = tag;
    decl->span = span;
    decl->enum_def = def;
    ARENA_VEC_PUSH(p->arena, p->pending, AstDecl *) = decl;
}

static void parse_decl_specs(Parser *p, DeclSpecs *specs) {
    AstType *type = ARENA_NEW(p->arena, AstType);
    *specs = (DeclSpecs){ .type = type, .storage = STORAGE_NONE };
    TypeSpecWords w = { .first = p->current };
    int words = 0;
    bool is_const = false, is_atomic = false, has_attributes = false;
    Token complex_tok = { 0 };   // `_Complex`, if there is one

    for (;;) {
        if (match(p, TOKEN_CONST)) { is_const = true; continue; }
        if (is_complex_word(p->current)) {
            if (complex_tok.start) parser_error_at(p, p->current, "duplicate `_Complex`", "repeated");
            complex_tok = p->current;
            if (words == 0) w.first = p->current;
            advance(p);
            continue;
        }
        if (token_is(p->current, "_Atomic")) {
            // `_Atomic(T)` is a type; `_Atomic` alone, a qualifier like `const`
            is_atomic = true;
            if (words == 0 && peek(p)->type == TOKEN_LPAREN) {
                w.first = p->current;
                advance(p);
                advance(p);
                type->kind = TYPE_TYPEOF;
                type->type_of.type = parse_type(p);
                consume(p, TOKEN_RPAREN, "expected `)` after the type in `_Atomic(...)`", "expected `)`");
                w.n_other++;
                words++;
            } else {
                advance(p);
            }
            continue;
        }
        if (is_ignored_word(p->current)) { advance(p); continue; }
        if (token_is(p->current, "_Noreturn")) {
            p->is_noreturn = true;
            advance(p);
            continue;
        }
        if (is_attribute_start(p->current) || is_std_attribute_start(p)) {
            parse_attributes(p, &specs->attrs);
            has_attributes = true;
            continue;
        }
        if (is_alignas(p->current)) {
            parse_alignas(p, &specs->attrs);
            has_attributes = true;
            continue;
        }

        if (is_thread_word(p->current)) {
            if (specs->is_thread_local) parser_error_at(p, p->current, "duplicate `__thread`", "repeated");
            specs->is_thread_local = true;
            specs->thread_tok = p->current;
            advance(p);
            has_attributes = true;   // Not a type: `__thread x;` still needs one
            continue;
        }

        TokenType t = p->current.type;
        if (t == TOKEN_TYPEDEF || t == TOKEN_EXTERN || t == TOKEN_STATIC ||
            t == TOKEN_AUTO || t == TOKEN_REGISTER) {
            // `auto` and `register` say nothing this compiler uses
            if (t != TOKEN_AUTO && t != TOKEN_REGISTER) {
                if (specs->is_typedef || specs->storage != STORAGE_NONE) {
                    parser_error_at(p, p->current, "a declaration can have only one storage class",
                                    "second storage class");
                }
                specs->is_typedef = t == TOKEN_TYPEDEF;
                specs->storage = t == TOKEN_EXTERN ? STORAGE_EXTERN
                               : t == TOKEN_STATIC ? STORAGE_STATIC : STORAGE_NONE;
                specs->storage_tok = p->current;
            }
            advance(p);
            continue;
        }

        int *count = t == TOKEN_SIGNED ? &w.n_signed : t == TOKEN_UNSIGNED ? &w.n_unsigned
                   : t == TOKEN_SHORT ? &w.n_short   : t == TOKEN_LONG ? &w.n_long
                   : t == TOKEN_INT ? &w.n_int       : t == TOKEN_CHAR_KW ? &w.n_char
                   : t == TOKEN_FLOAT ? &w.n_float   : t == TOKEN_DOUBLE ? &w.n_double
                   : t == TOKEN_VOID ? &w.n_void     : t == TOKEN_BOOL ? &w.n_bool
                   : token_is(p->current, "__int128") ? &w.n_int128
                   : NULL;
        if (count) {
            if (words == 0) w.first = p->current;
            advance(p);
            (*count)++;
            words++;
            continue;
        }
        if (is_float128_word(p->current)) {
            if (words == 0) w.first = p->current;
            advance(p);
            type->kind = TYPE_FLOAT128;
            w.n_other++;
            words++;
            continue;
        }
        if (t == TOKEN_STRUCT || t == TOKEN_UNION) {
            if (words == 0) w.first = p->current;
            parse_struct_or_union(p, type);
            w.n_other++;
            words++;
            continue;
        }
        if (t == TOKEN_ENUM) {
            if (words == 0) w.first = p->current;
            parse_enum(p, type);
            w.n_other++;
            words++;
            continue;
        }
        if (words == 0 && is_typeof(p->current)) {
            w.first = p->current;
            parse_typeof(p, type);
            w.n_other++;
            words++;
            continue;
        }
        // A typedef name is a type only where no other specifier came first: in
        // `unsigned T;`, `T` is the name being declared
        if (words == 0 && is_typedef_name(p, p->current)) {
            w.first = p->current;
            advance(p);
            type->kind = TYPE_TYPEDEF_NAME;
            type->typedef_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
            w.n_other++;
            words++;
            continue;
        }
        break;
    }

    if (words == 0 && complex_tok.start) {   // `_Complex` alone is `double _Complex`
        w.n_double = 1;
        words = 1;
    }
    if (words == 0 && has_attributes && check(p, TOKEN_SEMICOLON)) {
        specs->only_attributes = true;
        type->kind = TYPE_INT;
    } else if (words == 0) {
        parser_error_at(p, p->current, "expected type specifier", "expected a type here");
        type->kind = TYPE_INT;
    } else if (w.n_other > 1 || (w.n_other && words > 1)) {
        parser_error_at(p, w.first, "these type specifiers cannot be combined", "invalid type");
    } else if (!w.n_other) {
        type_from_words(p, &w, type);
    }
    if (complex_tok.start) {
        if (type->kind == TYPE_FLOAT || type->kind == TYPE_DOUBLE || type->kind == TYPE_LONG_DOUBLE) {
            type->is_complex = true;
        } else {
            parser_error_at(p, complex_tok, "only `float`, `double` and `long double` can be `_Complex`",
                            "integer complex types are not supported");
        }
    }
    type->is_const = is_const;
    type->is_atomic = is_atomic;
    specs->mode = p->mode;
    p->mode = (AstModeAttr){0};
}

static void parse_param_list(Parser *p, ArenaVec *params, bool *out_variadic) {
    *out_variadic = false;
    if (check(p, TOKEN_RPAREN)) return;   // `f()`: taken to mean no parameters
    do {
        if (match(p, TOKEN_ELLIPSIS)) {
            if (params->len == 0) {
                parser_error_at(p, p->previous,
                                "a variadic function needs at least one named parameter before `...`",
                                "`...` cannot be the first parameter");
            }
            *out_variadic = true;
            break;
        }
        Span start = p->current.span;
        DeclSpecs ps;
        parse_decl_specs(p, &ps);
        if (ps.storage != STORAGE_NONE || ps.is_typedef) {
            parser_error_at(p, ps.storage_tok, "a parameter cannot have a storage class", "not allowed here");
        }
        DeclName name = { .span = start };
        AstType *ptype = parse_declarator(p, ps.type, &name, DECLARATOR_EITHER);
        parse_attributes(p, &ps.attrs);
        ptype = with_mode(p, ptype, ps.mode);
        refuse_aligned(p, ps.attrs, "a parameter");
        // `f(void)`: no parameters
        if (params->len == 0 && ptype->kind == TYPE_VOID && !name.name && check(p, TOKEN_RPAREN)) break;
        ARENA_VEC_PUSH(p->arena, *params, AstField) = (AstField){ .type = ptype, .name = name.name, .span = name.span };
    } while (match(p, TOKEN_COMMA));
}

// The `[N]` and `(params)` after a declarator's name, which apply to `type` from the
// left: `a[2][3]` is an array of 2 arrays of 3
static AstType *parse_declarator_suffixes(Parser *p, AstType *type) {
    if (!check(p, TOKEN_LBRACKET) && !check(p, TOKEN_LPAREN)) return type;
    if (is_std_attribute_start(p)) return type;   // `int x [[maybe_unused]]`
    if (!enter_nesting(p)) {
        leave_nesting(p);
        return type;
    }

    AstType *t = ARENA_NEW(p->arena, AstType);
    if (match(p, TOKEN_LBRACKET)) {
        // `[static 10]` and `[restrict]` in parameters say nothing this compiler uses
        while (match(p, TOKEN_STATIC) || match(p, TOKEN_CONST) || is_ignored_word(p->current)) {
            if (is_ignored_word(p->current)) advance(p);
        }
        t->kind = TYPE_ARRAY;
        t->array.length = check(p, TOKEN_RBRACKET) ? NULL : parse_constant_operand(p);
        consume(p, TOKEN_RBRACKET, "expected `]` after array size", "expected `]`");
        t->array.elem = parse_declarator_suffixes(p, type);
    } else {
        advance(p);   // `(`
        ArenaVec params = {0};
        bool variadic = false;
        bool is_noreturn = p->is_noreturn;   // Not that of a function pointer in the list
        AstInitAttrs init_attrs = p->init_attrs;
        parse_param_list(p, &params, &variadic);
        p->is_noreturn = is_noreturn;
        p->init_attrs = init_attrs;
        consume(p, TOKEN_RPAREN, "expected `)` after function parameters", "expected `)`");
        t->kind = TYPE_FUNCTION;
        t->func.params = params.data;
        t->func.param_count = (int)params.len;
        t->func.is_variadic = variadic;
        t->func.ret = parse_declarator_suffixes(p, type);
    }
    leave_nesting(p);
    return t;
}

// Whether the `(` at p->current opens a nested declarator, `(*fp)`, rather than a
// parameter list
static bool paren_starts_declarator(Parser *p, DeclaratorMode mode) {
    if (mode == DECLARATOR_NAMED) return true;   // Parameters cannot come before the name
    const Token *next = peek(p);
    if (next->type == TOKEN_STAR || next->type == TOKEN_LPAREN || next->type == TOKEN_LBRACKET) return true;
    return mode == DECLARATOR_EITHER && next->type == TOKEN_IDENTIFIER && !is_typedef_name(p, *next) &&
           !is_ignored_word(*next) && !is_attribute_start(*next);
}

// A declarator applied to `base`: pointers, then a name (or a parenthesized declarator),
// then array and function suffixes. `int *(*fp)(char)` reads inside out: the suffixes
// bind tighter than the `*`s, so the parenthesized part is filled in last.
static AstType *parse_declarator(Parser *p, AstType *base, DeclName *out, DeclaratorMode mode) {
    if (!enter_nesting(p)) {
        leave_nesting(p);
        return base;
    }
    AstType *type = base;
    int levels = 0;
    while (match(p, TOKEN_STAR)) {
        if (++levels > PARSER_MAX_NESTING) {   // The type checker recurses once per level
            nesting_error(p, p->previous.span);
            break;
        }
        AstType *ptr = ARENA_NEW(p->arena, AstType);
        ptr->kind = TYPE_POINTER;
        ptr->pointee = type;
        for (;;) {
            if (match(p, TOKEN_CONST)) ptr->is_const = true;
            else if (token_is(p->current, "_Atomic")) {
                ptr->is_atomic = true;
                advance(p);
            } else if (is_ignored_word(p->current)) advance(p);
            else if (is_attribute_start(p->current)) skip_attributes(p, "a pointer; write it after the name");
            else break;
        }
        type = ptr;
    }

    AstType *hole = NULL;    // Stands for `type` plus its suffixes inside `( ... )`
    AstType *inner = NULL;   // The parenthesized declarator, built on `hole`
    if (check(p, TOKEN_LPAREN) && paren_starts_declarator(p, mode)) {
        advance(p);
        skip_attributes(p, "a nested declarator; write it at the end");
        hole = ARENA_NEW(p->arena, AstType);
        inner = parse_declarator(p, hole, out, mode);
        consume(p, TOKEN_RPAREN, "expected `)` to close the declarator", "expected `)`");
    } else if (check(p, TOKEN_IDENTIFIER) && mode != DECLARATOR_ABSTRACT) {
        if (out) {
            out->name = intern_slice(p->interner, p->current.start, (size_t)p->current.length);
            out->span = p->current.span;
        }
        advance(p);
    } else if (mode == DECLARATOR_NAMED) {
        parser_error_at(p, p->current, "expected a name in this declaration", "expected identifier");
    }

    type = parse_declarator_suffixes(p, type);
    if (hole) {
        // Put `type` where `hole` is in the chain of pointers, arrays and functions
        // `inner` built (all new nodes); `(x)` built none, so `inner` is `hole` itself
        AstType **slot = &inner;
        while (*slot != hole) {
            AstType *t = *slot;
            if (t->kind == TYPE_POINTER)       slot = &t->pointee;
            else if (t->kind == TYPE_ARRAY)    slot = &t->array.elem;
            else if (t->kind == TYPE_FUNCTION) slot = &t->func.ret;
            else break;
        }
        *slot = type;
        type = inner;
    }
    leave_nesting(p);
    return type;
}

// A type name, as in a cast, `sizeof(T)` or `va_arg(ap, T)`: `const char *`, `int (*)(void)`
static AstType *parse_type(Parser *p) {
    DeclSpecs specs;
    parse_decl_specs(p, &specs);
    if (specs.storage != STORAGE_NONE || specs.is_typedef) {
        parser_error_at(p, specs.storage_tok, "a type name cannot have a storage class", "not allowed here");
    }
    refuse_aligned(p, specs.attrs, "a type name; use a typedef");
    return parse_declarator(p, specs.type, NULL, DECLARATOR_ABSTRACT);
}

// ============================================================================
// 3. PRATT EXPRESSION PARSER
// ============================================================================

typedef enum {
    PREC_NONE = 0,
    PREC_COMMA,       // ,
    PREC_ASSIGN,      // = += -= *= /= %= &= |= ^= <<= >>=
    PREC_CONDITIONAL, // ?:
    PREC_OR,          // ||
    PREC_AND,         // &&
    PREC_BIT_OR,      // |
    PREC_BIT_XOR,     // ^
    PREC_BIT_AND,     // &
    PREC_EQUALITY,    // == !=
    PREC_COMPARISON,  // < <= > >=
    PREC_SHIFT,       // << >>
    PREC_TERM,        // + -
    PREC_FACTOR,      // * / %
    PREC_UNARY,       // ! ~ - * & ++ --
    PREC_POSTFIX      // () [] . -> ++ --
} Precedence;

static Precedence get_infix_precedence(TokenType type) {
    switch (type) {
        case TOKEN_COMMA:
            return PREC_COMMA;
        case TOKEN_EQUAL:
        case TOKEN_PLUS_EQUAL:
        case TOKEN_MINUS_EQUAL:
        case TOKEN_STAR_EQUAL:
        case TOKEN_SLASH_EQUAL:
        case TOKEN_PERCENT_EQUAL:
        case TOKEN_AMP_EQUAL:
        case TOKEN_PIPE_EQUAL:
        case TOKEN_CARET_EQUAL:
        case TOKEN_LSHIFT_EQUAL:
        case TOKEN_RSHIFT_EQUAL:
            return PREC_ASSIGN;
        case TOKEN_QUESTION:
            return PREC_CONDITIONAL;
        case TOKEN_PIPE_PIPE:
            return PREC_OR;
        case TOKEN_AMP_AMP:
            return PREC_AND;
        case TOKEN_PIPE:
            return PREC_BIT_OR;
        case TOKEN_CARET:
            return PREC_BIT_XOR;
        case TOKEN_AMPERSAND:
            return PREC_BIT_AND;
        case TOKEN_EQUAL_EQUAL:
        case TOKEN_BANG_EQUAL:
            return PREC_EQUALITY;
        case TOKEN_LT:
        case TOKEN_LT_EQUAL:
        case TOKEN_GT:
        case TOKEN_GT_EQUAL:
            return PREC_COMPARISON;
        case TOKEN_LSHIFT:
        case TOKEN_RSHIFT:
            return PREC_SHIFT;
        case TOKEN_PLUS:
        case TOKEN_MINUS:
            return PREC_TERM;
        case TOKEN_STAR:
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
            return PREC_FACTOR;
        case TOKEN_LPAREN:
        case TOKEN_LBRACKET:
        case TOKEN_DOT:
        case TOKEN_ARROW:
        case TOKEN_PLUS_PLUS:
        case TOKEN_MINUS_MINUS:
            return PREC_POSTFIX;
        default:
            return PREC_NONE;
    }
}

static AstExpr *parse_expression_prec(Parser *p, Precedence min_prec);
static AstExpr *parse_initializer(Parser *p);
static AstStmt *parse_block(Parser *p);
static AstExpr *parse_operators(Parser *p, AstExpr *lhs, Precedence min_prec);
static AstExpr *finish_expr(Parser *p, AstExpr *e);

// The type operand of `e`. Later passes go into the expressions in it (array lengths,
// `typeof`), so they count for the height of `e`.
static AstType *parse_type_of(Parser *p, AstExpr *e) {
    int outer = p->tallest;
    p->tallest = 0;
    AstType *type = parse_type(p);
    if (p->tallest > e->type_depth) e->type_depth = p->tallest;
    if (outer > p->tallest) p->tallest = outer;
    return type;
}

// A full expression, which the comma operator may join from several
static AstExpr *parse_expression(Parser *p) {
    return parse_expression_prec(p, PREC_COMMA);
}

// An expression where a comma means something else: an argument, an initializer
static AstExpr *parse_assignment(Parser *p) {
    return parse_expression_prec(p, PREC_ASSIGN);
}

// The value of a character constant's token, e.g. `'a'`, `'\n'`, `'\xff'` or `'\033'`
// A number token is a floating constant if it has a `.` or an exponent (`e`, or `p`
// in hex)
static bool number_is_float(Token tok) {
    bool is_hex = tok.length > 1 && tok.start[0] == '0' && (tok.start[1] == 'x' || tok.start[1] == 'X');
    for (int i = 0; i < tok.length; i++) {
        char c = tok.start[i];
        if (c == '.') return true;
        if (!is_hex && (c == 'e' || c == 'E')) return true;
        if (is_hex && (c == 'p' || c == 'P')) return true;
    }
    return false;
}

static bool copy_number(Parser *p, Token tok, char *buf, size_t cap) {
    if ((size_t)tok.length >= cap) {
        parser_error_at(p, tok, "numeric constant is too long", "too many characters");
        buf[0] = '0';
        buf[1] = '\0';
        return false;
    }
    memcpy(buf, tok.start, (size_t)tok.length);
    buf[tok.length] = '\0';
    return true;
}

static void invalid_suffix(Parser *p, Token tok, const char *suffix, const char *kind) {
    char msg[160];
    snprintf(msg, sizeof(msg), "invalid suffix `%.40s` on %s constant", suffix, kind);
    parser_error_at(p, tok, msg, "not a valid number");
}

// Removes the `i` or `j` of an imaginary constant from the suffix at `end`: `1.0i`, `1.0fi`,
// `1.0iF`. Returns whether there was one.
static bool take_imaginary(char *end) {
    for (char *s = end; *s; s++) {
        if (*s == 'i' || *s == 'I' || *s == 'j' || *s == 'J') {
            memmove(s, s + 1, strlen(s));
            return true;
        }
    }
    return false;
}

// The value of integer constant `tok`, with its suffix as INT_LIT_* bits in `flags`
static long long parse_int_literal(Parser *p, Token tok, int *flags) {
    char buf[128];
    *flags = 0;
    if (!copy_number(p, tok, buf, sizeof(buf))) return 0;
    bool is_bin = buf[0] == '0' && (buf[1] == 'b' || buf[1] == 'B');
    char *end = NULL;
    errno = 0;
    unsigned long long v = is_bin ? strtoull(buf + 2, &end, 2) : strtoull(buf, &end, 0);
    if ((is_bin && end == buf + 2) || ((buf[1] == 'x' || buf[1] == 'X') && end == buf + 1)) {
        invalid_suffix(p, tok, buf + 1, "integer");   // `0x` or `0b` with no digits
        return 0;
    }
    if (errno == ERANGE) {
        parser_error_at(p, tok, "integer literal is too large", "does not fit in `unsigned long`");
    }
    if (buf[0] == '0' && buf[1] != '\0') *flags |= INT_LIT_NOT_DEC;
    if (take_imaginary(end)) {
        parser_error_at(p, tok, "integer imaginary constants are not supported",
                        "write a floating constant, such as `2.0i`");
        return 0;
    }

    // `u`, `l`/`ll` (same case twice) in either order
    const char *s = end;
    bool is_unsigned = false;
    int longs = 0;
    for (int part = 0; part < 2; part++) {
        if (!is_unsigned && (*s == 'u' || *s == 'U')) {
            is_unsigned = true;
            s++;
        } else if (longs == 0 && (*s == 'l' || *s == 'L')) {
            longs = s[1] == s[0] ? 2 : 1;
            s += longs;
        }
    }
    if (*s != '\0') {
        invalid_suffix(p, tok, end, "integer");
        return 0;
    }
    if (is_unsigned) *flags |= INT_LIT_UNSIGNED;
    if (longs > 0) *flags |= INT_LIT_LONG;
    if (longs > 1) *flags |= INT_LIT_LONG_LONG;
    return (long long)v;
}

static double parse_float_literal(Parser *p, Token tok, int *flags) {
    char buf[128];
    *flags = 0;
    if (!copy_number(p, tok, buf, sizeof(buf))) return 0;
    char *end = NULL;
    double v = strtod(buf, &end);
    if (take_imaginary(end)) *flags |= LIT_IMAGINARY;
    if (end[0] == '\0') return v;
    if ((end[0] == 'f' || end[0] == 'F') && end[1] == '\0') {
        *flags |= LIT_FLOAT;
        return v;
    }
    if ((end[0] == 'l' || end[0] == 'L') && end[1] == '\0') {
        *flags |= LIT_LONG_DOUBLE;   // The caller reads it again in full precision
        return v;
    }
    if (((end[0] == 'q' || end[0] == 'Q') && end[1] == '\0') || strcmp(end, "f128") == 0 || strcmp(end, "F128") == 0) {
        parser_error_at(p, tok, "`__float128` constants are not supported yet", "`q` or `f128` suffix");
        return v;
    }
    if (end[0] != '\0') invalid_suffix(p, tok, end, "floating");
    return v;
}

static char decode_char_token(Token tok) {
    if (tok.length >= 4 && tok.start[1] == '\\') {
        const char *e = tok.start + 2;
        const char *end = tok.start + tok.length - 1;   // The closing quote
        switch (*e) {
            case 'n':  return '\n';
            case 't':  return '\t';
            case 'r':  return '\r';
            case 'a':  return '\a';
            case 'b':  return '\b';
            case 'f':  return '\f';
            case 'v':  return '\v';
            case '\\': return '\\';
            case '\'': return '\'';
            case '"':  return '"';
            case '?':  return '?';
            case 'x': {
                unsigned v = 0;
                for (e++; e < end && isxdigit((unsigned char)*e); e++) {
                    v = v * 16 + (unsigned)(isdigit((unsigned char)*e) ? *e - '0' : (*e | 0x20) - 'a' + 10);
                }
                return (char)(unsigned char)v;
            }
            default:
                if (*e >= '0' && *e <= '7') {
                    unsigned v = 0;
                    for (int n = 0; n < 3 && e < end && *e >= '0' && *e <= '7'; n++, e++) v = v * 8 + (unsigned)(*e - '0');
                    return (char)(unsigned char)v;
                }
                return *e;
        }
    }
    return tok.length >= 3 ? tok.start[1] : '\0';
}

// Appends the characters of string literal `tok`, with its escape sequences decoded
static void unescape_string(Parser *p, Token tok, ArenaVec *buf) {
    const char *raw = tok.start + 1;
    int n = tok.length - 2;
    for (int i = 0; i < n; i++) {
        char c = raw[i];
        if (c == '\\' && i + 1 < n) {
            c = raw[++i];
            switch (c) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                case 'a': c = '\a'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'v': c = '\v'; break;
                case 'x': {
                    int v = 0;
                    while (i + 1 < n && isxdigit((unsigned char)raw[i + 1])) {
                        char h = raw[++i];
                        v = v * 16 + (isdigit((unsigned char)h) ? h - '0' : tolower((unsigned char)h) - 'a' + 10);
                        v &= 0xff;
                    }
                    c = (char)v;
                    break;
                }
                default:
                    if (c >= '0' && c <= '7') {
                        int v = c - '0';
                        for (int k = 0; k < 2 && i + 1 < n && raw[i + 1] >= '0' && raw[i + 1] <= '7'; k++) {
                            v = v * 8 + (raw[++i] - '0');
                        }
                        c = (char)v;
                    }
                    break;   // `\\`, `\"`, `\'` and `\?` stand for themselves
            }
        }
        ARENA_VEC_PUSH(p->arena, *buf, char) = c;
    }
}

// `_Generic(expr, int: a, char *: b, default: c)`
static AstExpr *parse_generic(Parser *p) {
    AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
    expr->kind = EXPR_GENERIC;
    expr->span = p->current.span;
    advance(p);
    consume(p, TOKEN_LPAREN, "expected `(` after `_Generic`", "expected `(`");
    expr->generic.operand = parse_assignment(p);
    ArenaVec cases = {0};
    while (match(p, TOKEN_COMMA)) {
        AstGenericCase one = { .span = p->current.span };
        if (!match(p, TOKEN_DEFAULT)) one.type = parse_type_of(p, expr);
        consume(p, TOKEN_COLON, "expected `:` after the type in `_Generic`", "expected `:`");
        one.value = parse_assignment(p);
        ARENA_VEC_PUSH(p->arena, cases, AstGenericCase) = one;
    }
    if (cases.len == 0) {
        parser_error_at(p, p->current, "`_Generic` needs at least one `type: value`", "expected `,` and a type");
    }
    consume(p, TOKEN_RPAREN, "expected `)` after `_Generic`", "expected `)`");
    expr->generic.cases = cases.data;
    expr->generic.count = (int)cases.len;
    return expr;
}

// `typeof(int *)` or `typeof(x + 1)`
static void parse_typeof(Parser *p, AstType *type) {
    type->kind = TYPE_TYPEOF;
    advance(p);
    consume(p, TOKEN_LPAREN, "expected `(` after `typeof`", "expected `(`");
    skip_extension(p);
    if (is_type_start(p)) type->type_of.type = parse_type(p);
    else type->type_of.expr = parse_expression(p);
    consume(p, TOKEN_RPAREN, "expected `)` after the operand of `typeof`", "expected `)`");
}

// `_Alignof(T)` or `__alignof__ expr`, after the keyword. After `_Alignas`, `(N)` gives N
// itself.
static AstExpr *parse_alignof(Parser *p, Token tok) {
    AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
    expr->kind = EXPR_SIZEOF;
    expr->span = tok.span;
    expr->size_of.is_alignof = true;
    bool is_statement = check(p, TOKEN_LPAREN) && peek(p)->type == TOKEN_LBRACE;   // `({ ... })`
    if (is_statement || !match(p, TOKEN_LPAREN)) {
        expr->size_of.operand = parse_expression_prec(p, PREC_UNARY);
        return expr;
    }
    skip_extension(p);
    AstExpr *operand = NULL;
    if (is_type_start(p)) expr->size_of.type = parse_type_of(p, expr);
    else operand = parse_expression(p);
    consume(p, TOKEN_RPAREN, "expected `)` after the operand", "expected `)` here");
    if (!operand) return expr;
    if (is_alignas(tok)) return operand;
    expr->size_of.operand = parse_operators(p, operand, PREC_UNARY);
    return expr;
}

static AstExpr *parse_prefix(Parser *p) {
    skip_extension(p);
    Token tok = p->current;

    if (is_alignof(tok)) {
        advance(p);
        return parse_alignof(p, tok);
    }

    if (tok.type == TOKEN_AMP_AMP && peek(p)->type == TOKEN_IDENTIFIER) {   // gcc's `&&label`
        advance(p);
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_LABEL_ADDR;
        expr->span = p->current.span;
        expr->ident = intern_slice(p->interner, p->current.start, (size_t)p->current.length);
        advance(p);
        return expr;
    }

    if (token_is(tok, "__real__") || token_is(tok, "__imag__")) {   // gcc's parts of a complex value
        advance(p);
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_COMPLEX_PART;
        expr->span = tok.span;
        expr->int_lit_flags = token_is(tok, "__imag__") ? LIT_IMAGINARY : 0;
        expr->unary.operand = parse_expression_prec(p, PREC_UNARY);
        return expr;
    }

    if (match(p, TOKEN_NUMBER)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->span = tok.span;
        if (number_is_float(tok)) {
            expr->kind = EXPR_FLOAT_LIT;
            expr->float_val = parse_float_literal(p, tok, &expr->int_lit_flags);
            if (expr->int_lit_flags & LIT_LONG_DOUBLE) {
                char buf[128];
                copy_number(p, tok, buf, sizeof(buf));
                expr->ld_val = ld_make(strtold(buf, NULL));
            }
        } else {
            expr->kind = EXPR_INT_LIT;
            expr->int_val = parse_int_literal(p, tok, &expr->int_lit_flags);
        }
        return expr;
    }

    if (match(p, TOKEN_CHAR)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_CHAR_LIT;
        expr->span = tok.span;
        expr->char_val = decode_char_token(tok);
        return expr;
    }

    if (match(p, TOKEN_STRING)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_STRING_LIT;
        expr->span = tok.span;

        // Adjacent literals are one string (C11 5.1.1.2 phase 6): `"a" "b"`, and the
        // pieces macros put together, like `"%" PRId64`
        ArenaVec buf = {0};
        unescape_string(p, tok, &buf);
        while (check(p, TOKEN_STRING)) {
            unescape_string(p, p->current, &buf);
            advance(p);
        }
        ARENA_VEC_PUSH(p->arena, buf, char) = '\0';
        expr->str_val = intern_slice(p->interner, buf.data, buf.len - 1);
        expr->str_len = buf.len - 1;
        return expr;
    }

    if (tok.type == TOKEN_IDENTIFIER && token_is(tok, "__builtin_offsetof")) {
        // `offsetof(T, m)` from <stddef.h>: a type operand, then a member designator
        advance(p);
        consume(p, TOKEN_LPAREN, "expected `(` after `__builtin_offsetof`", "expected `(`");
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_OFFSETOF;
        expr->span = tok.span;
        expr->offset_of.type = parse_type_of(p, expr);
        consume(p, TOKEN_COMMA, "expected `,` after the type in `offsetof`", "expected `,`");
        ArenaVec steps = {0};
        for (bool first = true;; first = false) {
            AstDesignator step = { NULL, NULL, p->current.span };
            if (first || match(p, TOKEN_DOT)) {
                if (!check(p, TOKEN_IDENTIFIER)) {
                    parser_error_at(p, p->current, "expected a member name in `offsetof`", "expected a name");
                    break;
                }
                step.field = intern_slice(p->interner, p->current.start, (size_t)p->current.length);
                step.span = p->current.span;
                advance(p);
            } else if (match(p, TOKEN_LBRACKET)) {
                step.index = parse_expression(p);
                consume(p, TOKEN_RBRACKET, "expected `]` in `offsetof`", "expected `]`");
            } else {
                break;
            }
            ARENA_VEC_PUSH(p->arena, steps, AstDesignator) = step;
        }
        expr->offset_of.steps = steps.data;
        expr->offset_of.step_count = (int)steps.len;
        consume(p, TOKEN_RPAREN, "expected `)` after `offsetof`", "expected `)`");
        return expr;
    }

    if (tok.type == TOKEN_IDENTIFIER && tok.length == 6 && memcmp(tok.start, "va_arg", 6) == 0) {
        // `va_arg(ap, T)` takes a type operand, so it cannot be parsed as a call
        advance(p);
        consume(p, TOKEN_LPAREN, "expected `(` after `va_arg`", "expected `(`");
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_VA_ARG;
        expr->span = tok.span;
        expr->va_arg.ap = parse_expression_prec(p, PREC_ASSIGN + 1);
        consume(p, TOKEN_COMMA, "expected `,` between `va_arg` operands", "expected `,`");
        expr->va_arg.type = parse_type_of(p, expr);
        consume(p, TOKEN_RPAREN, "expected `)` after `va_arg` type", "expected `)`");
        return expr;
    }

    if (token_is(tok, "_Generic")) return parse_generic(p);

    if (match(p, TOKEN_IDENTIFIER)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_IDENT;
        expr->span = tok.span;
        expr->ident = intern_slice(p->interner, tok.start, (size_t)tok.length);
        return expr;
    }

    if (match(p, TOKEN_LPAREN)) {
        skip_extension(p);
        if (match(p, TOKEN_LBRACE)) {
            AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
            expr->kind = EXPR_STMT;
            expr->span = tok.span;
            int outer = p->tallest;
            p->tallest = 0;
            expr->stmt = parse_block(p);
            expr->type_depth = p->tallest;
            if (outer > p->tallest) p->tallest = outer;
            consume(p, TOKEN_RPAREN, "expected `)` after the block of a statement expression", "expected `)`");
            return expr;
        }
        // `(T)expr`: a type name right after `(` makes it a cast
        if (is_type_start(p)) {
            AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
            expr->kind = EXPR_CAST;
            expr->span = tok.span;
            AstType *type = parse_type_of(p, expr);
            consume(p, TOKEN_RPAREN, "expected `)` after the type in a cast", "expected `)` here");
            if (check(p, TOKEN_LBRACE)) {
                expr->kind = EXPR_COMPOUND;
                expr->compound.type = type;
                expr->compound.init = parse_initializer(p);
                return expr;
            }
            expr->cast.type = type;
            expr->cast.operand = parse_expression_prec(p, PREC_UNARY);
            return expr;
        }
        AstExpr *inner = parse_expression(p);
        consume(p, TOKEN_RPAREN, "unclosed parenthesized expression", "expected `)` here");
        return inner;
    }

    if (match(p, TOKEN_SIZEOF)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_SIZEOF;
        expr->span = tok.span;
        bool is_statement = check(p, TOKEN_LPAREN) && peek(p)->type == TOKEN_LBRACE;   // `sizeof ({ ... })`
        if (!is_statement && match(p, TOKEN_LPAREN)) {
            AstExpr *operand = NULL;
            skip_extension(p);
            if (is_type_start(p)) {
                expr->size_of.type = parse_type_of(p, expr);
            } else {
                operand = parse_expression(p);
            }
            consume(p, TOKEN_RPAREN, "expected `)` after the operand of `sizeof`", "expected `)` here");
            if (!operand && check(p, TOKEN_LBRACE)) {   // `sizeof (int[]){ 1, 2 }`
                operand = ARENA_NEW(p->arena, AstExpr);
                operand->kind = EXPR_COMPOUND;
                operand->span = tok.span;
                operand->compound.type = expr->size_of.type;
                operand->type_depth = expr->type_depth;
                operand->compound.init = parse_initializer(p);
                expr->size_of.type = NULL;
                finish_expr(p, operand);
            }
            // The parentheses may only be the start: `sizeof (x)[0]`, `sizeof (p)->field`
            if (operand) expr->size_of.operand = parse_operators(p, operand, PREC_UNARY);
        } else {
            expr->size_of.operand = parse_expression_prec(p, PREC_UNARY);
        }
        return expr;
    }

    if (match(p, TOKEN_MINUS) || match(p, TOKEN_PLUS) || match(p, TOKEN_BANG) || match(p, TOKEN_TILDE) ||
        match(p, TOKEN_STAR)  || match(p, TOKEN_AMPERSAND)) {
        Token op = p->previous;
        AstExpr *operand = parse_expression_prec(p, PREC_UNARY);
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_UNARY;
        expr->span = op.span;
        expr->unary.op = op.type;
        expr->unary.operand = operand;
        return expr;
    }

    if (match(p, TOKEN_PLUS_PLUS) || match(p, TOKEN_MINUS_MINUS)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_INC_DEC;
        expr->span = tok.span;
        expr->inc_dec.op = tok.type;
        expr->inc_dec.target = parse_expression_prec(p, PREC_UNARY);
        expr->inc_dec.is_prefix = true;
        return expr;
    }

    parser_error_at(p, tok, "expected expression", "unexpected token");
    advance(p);
    AstExpr *err = ARENA_NEW(p->arena, AstExpr);
    err->kind = EXPR_INT_LIT;
    err->span = tok.span;
    return err;
}

static AstExpr *parse_infix(Parser *p, AstExpr *lhs) {
    Token op = p->previous;

    if (op.type == TOKEN_PLUS_PLUS || op.type == TOKEN_MINUS_MINUS) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_INC_DEC;
        expr->span = op.span;
        expr->inc_dec.op = op.type;
        expr->inc_dec.target = lhs;
        return expr;
    }

    if (op.type == TOKEN_LPAREN) {
        ArenaVec args = {0};
        if (!check(p, TOKEN_RPAREN)) {
            do {
                AstExpr *arg = parse_assignment(p);
                ARENA_VEC_PUSH(p->arena, args, AstExpr *) = arg;
            } while (match(p, TOKEN_COMMA));
        }
        consume(p, TOKEN_RPAREN, "expected `)` after function arguments", "expected `)`");

        AstExpr *call = ARENA_NEW(p->arena, AstExpr);
        call->kind = EXPR_CALL;
        call->span = op.span;
        call->call.callee = lhs;
        call->call.arg_count = (int)args.len;
        call->call.args = args.data;
        return call;
    }

    if (op.type == TOKEN_LBRACKET) {
        AstExpr *idx = parse_expression(p);
        consume(p, TOKEN_RBRACKET, "expected `]` after array index", "expected `]`");

        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_INDEX;
        expr->span = op.span;
        expr->index.array = lhs;
        expr->index.index = idx;
        return expr;
    }

    if (op.type == TOKEN_DOT || op.type == TOKEN_ARROW) {
        consume(p, TOKEN_IDENTIFIER, "expected field name after member access operator", "expected field identifier");
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_MEMBER;
        expr->span = p->previous.span;
        expr->member.object = lhs;
        expr->member.field = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        expr->member.is_arrow = (op.type == TOKEN_ARROW);
        return expr;
    }

    Precedence prec = get_infix_precedence(op.type);
    if (prec == PREC_CONDITIONAL) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_CONDITIONAL;
        expr->span = op.span;
        expr->conditional.cond = lhs;
        expr->conditional.then_expr = parse_expression(p);
        consume(p, TOKEN_COLON, "expected `:` in a conditional expression", "expected `:`");
        expr->conditional.else_expr = parse_expression_prec(p, PREC_CONDITIONAL);
        return expr;
    }
    if (prec == PREC_ASSIGN) {
        AstExpr *rhs = parse_expression_prec(p, PREC_ASSIGN);
        AstExpr *assign = ARENA_NEW(p->arena, AstExpr);
        assign->kind = EXPR_ASSIGN;
        assign->span = op.span;
        assign->assign.op = op.type;
        assign->assign.target = lhs;
        assign->assign.value = rhs;
        return assign;
    }

    AstExpr *rhs = parse_expression_prec(p, (Precedence)(prec + 1));
    AstExpr *bin = ARENA_NEW(p->arena, AstExpr);
    bin->kind = EXPR_BINARY;
    bin->span = op.span;
    bin->binary.op = op.type;
    bin->binary.lhs = lhs;
    bin->binary.rhs = rhs;
    return bin;
}

static int expr_height(const AstExpr *e) {
    return e ? e->depth : 0;
}

static int max_int(int a, int b) {
    return a > b ? a : b;
}

// Record the height of a new node from its (already finished) children. A chain like
// `a + b + c + ...` is parsed by a loop, not recursion, yet builds a tree as tall as the
// chain is long, and later passes recurse over that tree.
static AstExpr *finish_expr(Parser *p, AstExpr *e) {
    int h = 0;
    switch (e->kind) {
        case EXPR_UNARY:
        case EXPR_COMPLEX_PART: h = expr_height(e->unary.operand); break;
        case EXPR_INC_DEC: h = expr_height(e->inc_dec.target); break;
        case EXPR_BINARY:  h = max_int(expr_height(e->binary.lhs), expr_height(e->binary.rhs)); break;
        case EXPR_CONDITIONAL:
            h = max_int(expr_height(e->conditional.cond),
                        max_int(expr_height(e->conditional.then_expr), expr_height(e->conditional.else_expr)));
            break;
        case EXPR_ASSIGN:  h = max_int(expr_height(e->assign.target), expr_height(e->assign.value)); break;
        case EXPR_MEMBER:  h = expr_height(e->member.object); break;
        case EXPR_INDEX:   h = max_int(expr_height(e->index.array), expr_height(e->index.index)); break;
        case EXPR_VA_ARG:  h = expr_height(e->va_arg.ap); break;
        case EXPR_CAST:    h = expr_height(e->cast.operand); break;
        case EXPR_COMPOUND: h = e->compound.init->depth; break;
        case EXPR_SIZEOF:  h = expr_height(e->size_of.operand); break;
        case EXPR_GENERIC:
            h = expr_height(e->generic.operand);
            for (int i = 0; i < e->generic.count; i++) h = max_int(h, expr_height(e->generic.cases[i].value));
            break;
        case EXPR_CALL:
            h = expr_height(e->call.callee);
            for (int i = 0; i < e->call.arg_count; i++) h = max_int(h, expr_height(e->call.args[i]));
            break;
        default:
            break;
    }
    e->depth = max_int(h, e->type_depth) + 1;
    p->tallest = max_int(p->tallest, e->depth);
    if (e->depth > PARSER_MAX_NESTING) nesting_error(p, e->span);
    return e;
}

// Parses the operators after `lhs` that bind at least as tightly as `min_prec`
static AstExpr *parse_operators(Parser *p, AstExpr *lhs, Precedence min_prec) {
    while (!p->too_deep && min_prec <= get_infix_precedence(p->current.type)) {
        advance(p);
        lhs = finish_expr(p, parse_infix(p, lhs));
    }
    return lhs;
}

static AstExpr *parse_expression_prec(Parser *p, Precedence min_prec) {
    if (!enter_nesting(p)) {
        leave_nesting(p);
        AstExpr *err = ARENA_NEW(p->arena, AstExpr);
        err->kind = EXPR_INT_LIT;
        err->span = p->current.span;
        err->depth = 1;
        return err;
    }

    AstExpr *lhs = parse_operators(p, finish_expr(p, parse_prefix(p)), min_prec);
    leave_nesting(p);
    return lhs;
}

// An operand that cannot contain an assignment: an array size, a bit-field width
static AstExpr *parse_constant_operand(Parser *p) {
    return parse_expression_prec(p, PREC_ASSIGN + 1);
}

static bool is_static_assert(Token tok) {
    return token_is(tok, "_Static_assert") || token_is(tok, "static_assert");
}

static AstExpr *parse_prefix(Parser *p);

// `_Static_assert(cond, "message");`, which it adds to the pending declarations: checked
// in order with the struct definitions around it
static void parse_static_assert(Parser *p) {
    AstDecl *d = ARENA_NEW(p->arena, AstDecl);
    d->kind = DECL_STATIC_ASSERT;
    d->span = p->current.span;
    advance(p);
    if (!consume(p, TOKEN_LPAREN, "expected `(` after `_Static_assert`", "expected `(`")) return;
    d->static_assert_decl.cond = parse_constant_operand(p);
    if (match(p, TOKEN_COMMA)) {
        if (check(p, TOKEN_STRING)) d->static_assert_decl.message = parse_prefix(p);
        else parser_error_at(p, p->current, "expected a string literal as the message", "expected a string");
    }
    consume(p, TOKEN_RPAREN, "expected `)` after `_Static_assert`", "expected `)`");
    consume(p, TOKEN_SEMICOLON, "expected `;` after `_Static_assert(...)`", "expected `;`");
    ARENA_VEC_PUSH(p->arena, p->pending, AstDecl *) = d;
}

// An initializer: an expression, or a list `{ 1, .x = 2, [3] = { 4, 5 } }`
static AstExpr *parse_initializer(Parser *p) {
    if (!check(p, TOKEN_LBRACE)) return parse_assignment(p);
    AstExpr *list = ARENA_NEW(p->arena, AstExpr);
    list->kind = EXPR_INIT_LIST;
    list->span = p->current.span;
    list->depth = 1;
    if (!enter_nesting(p)) {
        leave_nesting(p);
        return list;
    }
    advance(p);
    ArenaVec items = {0};
    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        AstInitItem item = {0};
        ArenaVec steps = {0};
        while (check(p, TOKEN_DOT) || check(p, TOKEN_LBRACKET)) {
            AstDesignator step = { NULL, NULL, p->current.span };
            if (match(p, TOKEN_DOT)) {
                if (!check(p, TOKEN_IDENTIFIER)) {
                    parser_error_at(p, p->current, "expected a member name after `.`", "expected a name");
                    break;
                }
                step.field = intern_slice(p->interner, p->current.start, (size_t)p->current.length);
                step.span = p->current.span;
                advance(p);
            } else {
                advance(p);
                step.index = parse_constant_operand(p);
                consume(p, TOKEN_RBRACKET, "expected `]` after the index", "expected `]`");
            }
            ARENA_VEC_PUSH(p->arena, steps, AstDesignator) = step;
        }
        item.steps = steps.data;
        item.step_count = (int)steps.len;
        if (item.step_count > 0) {
            consume(p, TOKEN_EQUAL, "expected `=` after the designator", "expected `=`");
        }
        item.value = parse_initializer(p);
        list->depth = max_int(list->depth, item.value->depth + 1);
        ARENA_VEC_PUSH(p->arena, items, AstInitItem) = item;
        if (!match(p, TOKEN_COMMA)) break;
    }
    consume(p, TOKEN_RBRACE, "expected `,` or `}` in the initializer list", "expected `}`");
    leave_nesting(p);
    list->init_list.items = items.data;
    list->init_list.count = (int)items.len;
    return list;
}

// ============================================================================
// 4. STATEMENTS & BLOCKS
// ============================================================================

static AstStmt *parse_statement(Parser *p);

static AstStmt *parse_block(Parser *p) {
    Token lbrace = p->previous;
    ArenaVec stmts = {0};
    size_t outer_tags = p->enum_tags.len, outer_scope = p->enum_scope, outer_names = p->typedefs.len;
    p->enum_scope = outer_tags;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        AstStmt *st = parse_statement(p);
        ARENA_VEC_PUSH(p->arena, stmts, AstStmt *) = st;
        ensure_progress(p, before);
    }
    p->typedefs.len = outer_names;
    p->enum_tags.len = outer_tags;
    p->enum_scope = outer_scope;
    consume(p, TOKEN_RBRACE, "unclosed block `{`", "expected `}` to close block");

    AstStmt *blk = ARENA_NEW(p->arena, AstStmt);
    blk->kind = STMT_BLOCK;
    blk->span = lbrace.span;
    blk->block.stmt_count = (int)stmts.len;
    blk->block.stmts = stmts.data;
    return blk;
}

static AstStmt *parse_statement_node(Parser *p);

// Statements nest through blocks, `if`, loops and `switch`: bound the recursion
static AstStmt *parse_statement(Parser *p) {
    AstStmt *st;
    size_t outer_pending = p->pending.len;
    if (enter_nesting(p)) {
        st = parse_statement_node(p);
    } else {
        st = ARENA_NEW(p->arena, AstStmt);   // Empty block standing in for the rest
        st->kind = STMT_BLOCK;
        st->span = p->current.span;
    }
    leave_nesting(p);
    if (p->pending.len == outer_pending) return st;

    // Structs and enums defined in this statement are declared just before it, in the
    // same scope: `enum { N = 4 };` in a block is local to it
    int count = (int)(p->pending.len - outer_pending);
    AstStmt *tags = ARENA_NEW(p->arena, AstStmt);
    tags->kind = STMT_TAGS;
    tags->span = st->span;
    tags->tags.decls = ARENA_ARRAY(p->arena, AstDecl *, (size_t)count);
    tags->tags.decl_count = count;
    memcpy(tags->tags.decls, (AstDecl **)p->pending.data + outer_pending, sizeof(AstDecl *) * (size_t)count);
    p->pending.len = outer_pending;

    AstStmt *group = ARENA_NEW(p->arena, AstStmt);
    group->kind = STMT_BLOCK;
    group->span = st->span;
    group->block.is_decl_group = true;
    group->block.stmt_count = 2;
    group->block.stmts = ARENA_ARRAY(p->arena, AstStmt *, 2);
    group->block.stmts[0] = tags;
    group->block.stmts[1] = st;
    return group;
}

// A declaration inside a function: one STMT_VAR_DECL per name (`int a = 1, *b;`),
// grouped without opening a scope
static AstStmt *parse_local_declaration(Parser *p) {
    Span start_span = p->current.span;
    DeclSpecs specs;
    p->init_attrs = (AstInitAttrs){0};
    parse_decl_specs(p, &specs);
    AstInitAttrs spec_init = p->init_attrs;
    if (specs.is_thread_local && (specs.is_typedef || specs.storage == STORAGE_NONE)) {
        parser_error_at(p, specs.thread_tok, specs.is_typedef ? "a typedef cannot be `__thread`"
                        : "a `__thread` variable in a function must be `static` or `extern`",
                        "each thread has its own copy of a global, not of a local");
    }

    ArenaVec decls = {0};
    if (check(p, TOKEN_SEMICOLON)) {   // `struct P { ... };` declares only the struct
        warn_ignored_attributes(p, specs.attrs, false, PACKED_PLACEMENT);
    } else {
        do {
            DeclName name = { .span = p->current.span };
            p->init_attrs = spec_init;
            AstType *type = parse_declarator(p, specs.type, &name, DECLARATOR_NAMED);
            AstAttr *attrs = specs.attrs;
            p->saw_transparent = false;
            parse_attributes(p, &attrs);
            if (p->init_attrs.alias) {
                parser_error_at_span(p, p->init_attrs.alias_span, "`alias` is only supported at file scope",
                                     "a declaration in a function cannot be an alias");
            }
            if (p->init_attrs.section && (specs.storage != STORAGE_STATIC || specs.is_typedef)) {
                parser_error_at_span(p, p->init_attrs.section_span,
                                     "`section` in a function is only supported on a `static` variable",
                                     "other locals live on the stack");
            }
            if (p->saw_transparent) {
                parser_error_at(p, p->previous, "`transparent_union` is only supported on a union or typedef at file scope",
                                "not supported here");
                p->saw_transparent = false;
            }
            type = with_mode(p, type, specs.mode);
            if (specs.is_typedef) {
                // One alignment counts for a type: as in gcc, one before the name wins
                const AstAttr *before = specs.attrs;
                while (before && before->is_packed) before = before->next;
                if (before) attrs = specs.attrs;
            } else {
                warn_ignored_attributes(p, attrs, true, PACKED_PLACEMENT);
            }
            declare_ordinary_name(p, name.name, specs.is_typedef);   // Before its initializer, as in C
            AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
            stmt->kind = STMT_VAR_DECL;
            stmt->span = decls.len == 0 ? start_span : name.span;
            stmt->var_decl.type = type;
            stmt->var_decl.name = name.name;
            stmt->var_decl.attrs = attrs;
            stmt->var_decl.is_static = specs.storage == STORAGE_STATIC;
            stmt->var_decl.is_extern = specs.storage == STORAGE_EXTERN;
            stmt->var_decl.is_typedef = specs.is_typedef;
            stmt->var_decl.is_thread_local = specs.is_thread_local;
            stmt->var_decl.section = p->init_attrs.section;
            if (specs.is_typedef && check(p, TOKEN_EQUAL)) {
                parser_error_at(p, p->current, "a typedef cannot have an initializer", "remove the `= ...`");
            }
            stmt->var_decl.init = match(p, TOKEN_EQUAL) ? parse_initializer(p) : NULL;
            if (name.name) ARENA_VEC_PUSH(p->arena, decls, AstStmt *) = stmt;
        } while (match(p, TOKEN_COMMA));
    }
    consume(p, TOKEN_SEMICOLON, "expected `;` after variable declaration", "expected `;`");

    AstStmt **items = decls.data;
    if (items && decls.len == 1) return items[0];
    AstStmt *group = ARENA_NEW(p->arena, AstStmt);
    group->kind = STMT_BLOCK;
    group->span = start_span;
    group->block.is_decl_group = true;
    group->block.stmt_count = (int)decls.len;
    group->block.stmts = decls.data;
    return group;
}

// `__asm__ volatile (` or `asm (` starting a statement
static bool is_asm_start(Parser *p) {
    if (!token_is(p->current, "__asm__") && !token_is(p->current, "__asm") && !token_is(p->current, "asm")) return false;
    const Token *next = peek(p);
    return next->type == TOKEN_LPAREN || next->type == TOKEN_VOLATILE || next->type == TOKEN_GOTO ||
           is_ignored_word(*next);
}

// A string literal, as in `__asm__`; NULL after an error
static AstExpr *parse_asm_string(Parser *p, const char *what) {
    if (!check(p, TOKEN_STRING)) {
        char msg[96];
        snprintf(msg, sizeof(msg), "expected a string literal for the %s", what);
        parser_error_at(p, p->current, msg, "expected a string");
        return NULL;
    }
    return parse_prefix(p);
}

// `[name] "constraint" (expr), ...` up to the next `:` or `)`
static bool parse_asm_operands(Parser *p, ArenaVec *ops) {
    if (check(p, TOKEN_COLON) || check(p, TOKEN_RPAREN)) return true;
    do {
        AstAsmOperand op = { .span = p->current.span };
        if (match(p, TOKEN_LBRACKET)) {
            Token name = p->current;
            if (!consume(p, TOKEN_IDENTIFIER, "expected an operand name", "expected a name")) return false;
            op.name = intern_slice(p->interner, name.start, (size_t)name.length);
            if (!consume(p, TOKEN_RBRACKET, "expected `]` after the operand name", "expected `]`")) return false;
        }
        op.constraint = parse_asm_string(p, "operand's constraint");
        if (!op.constraint) return false;
        if (!consume(p, TOKEN_LPAREN, "expected `(` before the operand", "expected `(`")) return false;
        op.expr = parse_expression(p);
        if (!consume(p, TOKEN_RPAREN, "expected `)` after the operand", "expected `)`")) return false;
        ARENA_VEC_PUSH(p->arena, *ops, AstAsmOperand) = op;
    } while (match(p, TOKEN_COMMA));
    return true;
}

// `__asm__ [volatile] ("text" : outputs : inputs : clobbers);`. Without operands, the text
// is used as it is. `volatile` changes nothing: an `__asm__` is never removed or moved.
static AstStmt *parse_asm_statement(Parser *p) {
    AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
    stmt->kind = STMT_BLOCK;   // Until it is read without errors
    stmt->span = p->current.span;
    advance(p);
    while (!check(p, TOKEN_LPAREN) && !check(p, TOKEN_EOF)) {
        if (check(p, TOKEN_GOTO)) {
            parser_error_at(p, p->current, "`asm goto` is not supported", "jumps out of assembly are not supported");
        } else if (!check(p, TOKEN_VOLATILE) && !is_ignored_word(p->current)) {
            break;
        }
        advance(p);
    }
    if (!consume(p, TOKEN_LPAREN, "expected `(` after `__asm__`", "expected `(`")) return stmt;
    AstExpr *tmpl = parse_asm_string(p, "assembly text");
    if (!tmpl) return stmt;
    ArenaVec ops = {0}, clobbers = {0};
    int output_count = 0;
    bool is_basic = !check(p, TOKEN_COLON);
    for (int part = 0; part < 4 && match(p, TOKEN_COLON); part++) {
        if (part < 2) {
            if (!parse_asm_operands(p, &ops)) return stmt;
            if (part == 0) output_count = (int)ops.len;
        } else if (part == 2) {
            while (check(p, TOKEN_STRING)) {
                ARENA_VEC_PUSH(p->arena, clobbers, AstExpr *) = parse_prefix(p);
                if (!match(p, TOKEN_COMMA)) break;
            }
        } else {
            parser_error_at(p, p->previous, "`asm goto` labels are not supported", "jumps out of assembly are not supported");
            return stmt;
        }
    }
    if (!consume(p, TOKEN_RPAREN, "expected `)` after the `__asm__` operands", "expected `)`")) return stmt;
    consume(p, TOKEN_SEMICOLON, "expected `;` after `__asm__(...)`", "expected `;`");
    stmt->kind = STMT_ASM;
    stmt->asm_stmt.tmpl = tmpl;
    stmt->asm_stmt.operands = ops.data;
    stmt->asm_stmt.operand_count = (int)ops.len;
    stmt->asm_stmt.output_count = output_count;
    stmt->asm_stmt.clobbers = clobbers.data;
    stmt->asm_stmt.clobber_count = (int)clobbers.len;
    stmt->asm_stmt.is_basic = is_basic;
    return stmt;
}

static AstStmt *parse_statement_node(Parser *p) {
    // A `case` label inside a statement of a `switch`, as in Duff's device: a label that
    // the `switch` jumps to
    if (!p->nested_cases && (check(p, TOKEN_CASE) || check(p, TOKEN_DEFAULT))) {
        parser_error_at(p, p->current, check(p, TOKEN_CASE) ? "`case` label not inside a `switch`"
                                                            : "`default` label not inside a `switch`",
                        "no `switch` around it");
        advance(p);
        while (!check(p, TOKEN_COLON) && !check(p, TOKEN_SEMICOLON) && !check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
            advance(p);
        }
        match(p, TOKEN_COLON);
        return parse_statement(p);
    }
    if (p->nested_cases && (check(p, TOKEN_CASE) || check(p, TOKEN_DEFAULT))) {
        Span span = p->current.span;
        bool is_default = match(p, TOKEN_DEFAULT);
        AstExpr *value = NULL;
        if (!is_default) {
            advance(p);
            value = parse_constant_operand(p);
        }
        consume(p, TOKEN_COLON, is_default ? "expected `:` after `default`" : "expected `:` after `case` value",
                "expected `:`");
        char name[32];
        snprintf(name, sizeof(name), "case.%d", ++p->case_labels);
        AstStmt *label = ARENA_NEW(p->arena, AstStmt);
        label->kind = STMT_LABEL;
        label->span = span;
        label->jump.label = intern_cstr(p->interner, name);
        if (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_CASE) && !check(p, TOKEN_DEFAULT)) {
            label->jump.body = parse_statement(p);
        }
        AstStmt *jump = ARENA_NEW(p->arena, AstStmt);
        jump->kind = STMT_GOTO;
        jump->span = span;
        jump->jump.label = label->jump.label;
        AstStmt **stmts = ARENA_ARRAY(p->arena, AstStmt *, 1);
        stmts[0] = jump;
        ARENA_VEC_PUSH(p->arena, *p->nested_cases, AstSwitchCase) = (AstSwitchCase){
            .is_default = is_default, .value = value, .span = span, .stmts = stmts, .stmt_count = 1
        };
        return label;
    }
    if (match(p, TOKEN_LBRACE)) {
        return parse_block(p);
    }

    if (match(p, TOKEN_SEMICOLON)) {   // `while (*++p);`: nothing to do
        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_BLOCK;
        stmt->span = p->previous.span;
        return stmt;
    }

    if (is_asm_start(p)) return parse_asm_statement(p);

    if (is_static_assert(p->current)) {   // Goes before this empty statement, see parse_statement
        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_BLOCK;
        stmt->span = p->current.span;
        parse_static_assert(p);
        return stmt;
    }

    skip_extension(p);
    if (is_decl_start(p)) return parse_local_declaration(p);

    if (match(p, TOKEN_IF)) {
        Span if_span = p->previous.span;
        consume(p, TOKEN_LPAREN, "expected `(` after `if`", "expected `(`");
        AstExpr *cond = parse_expression(p);
        consume(p, TOKEN_RPAREN, "expected `)` after `if` condition", "expected `)`");

        AstStmt *then_br = parse_statement(p);
        AstStmt *else_br = match(p, TOKEN_ELSE) ? parse_statement(p) : NULL;

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_IF;
        stmt->span = if_span;
        stmt->if_stmt.cond = cond;
        stmt->if_stmt.then_branch = then_br;
        stmt->if_stmt.else_branch = else_br;
        return stmt;
    }

    if (match(p, TOKEN_WHILE)) {
        Span while_span = p->previous.span;
        consume(p, TOKEN_LPAREN, "expected `(` after `while`", "expected `(`");
        AstExpr *cond = parse_expression(p);
        consume(p, TOKEN_RPAREN, "expected `)` after `while` condition", "expected `)`");

        AstStmt *body = parse_statement(p);

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_WHILE;
        stmt->span = while_span;
        stmt->while_stmt.cond = cond;
        stmt->while_stmt.body = body;
        return stmt;
    }

    if (match(p, TOKEN_DO)) {
        Span do_span = p->previous.span;
        AstStmt *body = parse_statement(p);
        consume(p, TOKEN_WHILE, "expected `while` after the body of `do`", "expected `while`");
        consume(p, TOKEN_LPAREN, "expected `(` after `while`", "expected `(`");
        AstExpr *cond = parse_expression(p);
        consume(p, TOKEN_RPAREN, "expected `)` after `while` condition", "expected `)`");
        consume(p, TOKEN_SEMICOLON, "expected `;` after `do ... while (...)`", "expected `;`");

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_WHILE;
        stmt->span = do_span;
        stmt->while_stmt.cond = cond;
        stmt->while_stmt.body = body;
        stmt->while_stmt.is_do = true;
        return stmt;
    }

    if (match(p, TOKEN_FOR)) {
        Span for_span = p->previous.span;
        consume(p, TOKEN_LPAREN, "expected `(` after `for`", "expected `(`");
        size_t outer_names = p->typedefs.len;   // Names the initializer declares end with the loop

        AstStmt *init = NULL;
        if (!match(p, TOKEN_SEMICOLON)) {
            if (is_decl_start(p)) {
                init = parse_local_declaration(p);
            } else {
                Span init_span = p->current.span;
                AstExpr *init_expr = parse_expression(p);
                consume(p, TOKEN_SEMICOLON, "expected `;` after `for` initializer", "expected `;`");
                init = ARENA_NEW(p->arena, AstStmt);
                init->kind = STMT_EXPR;
                init->span = init_span;
                init->expr_stmt.expr = init_expr;
            }
        }

        AstExpr *cond = NULL;
        if (!check(p, TOKEN_SEMICOLON)) {
            cond = parse_expression(p);
        }
        consume(p, TOKEN_SEMICOLON, "expected `;` after `for` condition", "expected `;`");

        AstExpr *step = NULL;
        if (!check(p, TOKEN_RPAREN)) {
            step = parse_expression(p);
        }
        consume(p, TOKEN_RPAREN, "expected `)` after `for` clauses", "expected `)`");

        AstStmt *body = parse_statement(p);
        p->typedefs.len = outer_names;

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_FOR;
        stmt->span = for_span;
        stmt->for_stmt.init = init;
        stmt->for_stmt.cond = cond;
        stmt->for_stmt.step = step;
        stmt->for_stmt.body = body;
        return stmt;
    }

    if (match(p, TOKEN_SWITCH)) {
        Span sw_span = p->previous.span;
        consume(p, TOKEN_LPAREN, "expected `(` after `switch`", "expected `(`");
        AstExpr *cond = parse_expression(p);
        consume(p, TOKEN_RPAREN, "expected `)` after `switch` expression", "expected `)`");
        consume(p, TOKEN_LBRACE, "expected `{` to start `switch` body", "expected `{`");

        ArenaVec cases = {0}, nested = {0};
        ArenaVec *outer_nested = p->nested_cases;
        p->nested_cases = &nested;
        size_t outer_tags = p->enum_tags.len, outer_scope = p->enum_scope, outer_names = p->typedefs.len;
        p->enum_scope = outer_tags;

        while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
            bool is_def = false, is_unlabeled = false;
            AstExpr *val = NULL;
            Span arm_span = p->current.span;

            if (cases.len == 0 && !check(p, TOKEN_CASE) && !check(p, TOKEN_DEFAULT)) {
                // `switch (n) { T saved; case 0: ...`: never run, but `saved` is in scope below
                is_unlabeled = true;
            } else if (match(p, TOKEN_CASE)) {
                val = parse_constant_operand(p);
                consume(p, TOKEN_COLON, "expected `:` after `case` value", "expected `:`");
            } else if (match(p, TOKEN_DEFAULT)) {
                is_def = true;
                consume(p, TOKEN_COLON, "expected `:` after `default`", "expected `:`");
            } else {
                parser_error_at(p, p->current, "expected `case` or `default` inside `switch`", "unexpected statement");
                advance(p);
                continue;
            }

            ArenaVec arm = {0};
            while (!check(p, TOKEN_CASE) && !check(p, TOKEN_DEFAULT) &&
                   !check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
                unsigned long before = p->tokens_consumed;
                AstStmt *st = parse_statement(p);
                ARENA_VEC_PUSH(p->arena, arm, AstStmt *) = st;
                ensure_progress(p, before);
            }

            ARENA_VEC_PUSH(p->arena, cases, AstSwitchCase) = (AstSwitchCase){
                .is_default = is_def,
                .is_unlabeled = is_unlabeled,
                .value = val,
                .span = arm_span,
                .stmt_count = (int)arm.len,
                .stmts = arm.data
            };
        }

        p->typedefs.len = outer_names;
        p->enum_tags.len = outer_tags;
        p->enum_scope = outer_scope;
        p->nested_cases = outer_nested;
        consume(p, TOKEN_RBRACE, "unclosed `switch` body", "expected `}`");

        // `case` labels inside statements become arms that jump to them, after the others,
        // which now end with a `break` rather than run into these
        if (nested.len > 0) {
            AstSwitchCase *arms = cases.data;
            if (arms && cases.len > 0 && (cases.len > 1 || !arms[0].is_unlabeled)) {
                AstSwitchCase *last = &arms[cases.len - 1];
                AstStmt **stmts = ARENA_ARRAY(p->arena, AstStmt *, (size_t)last->stmt_count + 1);
                for (int i = 0; i < last->stmt_count; i++) stmts[i] = last->stmts[i];
                AstStmt *brk = ARENA_NEW(p->arena, AstStmt);
                brk->kind = STMT_BREAK;
                brk->span = p->previous.span;
                stmts[last->stmt_count] = brk;
                last->stmts = stmts;
                last->stmt_count++;
            }
            for (size_t i = 0; i < nested.len; i++) {
                ARENA_VEC_PUSH(p->arena, cases, AstSwitchCase) = ((AstSwitchCase *)nested.data)[i];
            }
        }

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_SWITCH;
        stmt->span = sw_span;
        stmt->switch_stmt.cond = cond;
        stmt->switch_stmt.case_count = (int)cases.len;
        {
            stmt->switch_stmt.cases = cases.data;
        }
        return stmt;
    }

    if (match(p, TOKEN_BREAK)) {
        Span bspan = p->previous.span;
        consume(p, TOKEN_SEMICOLON, "expected `;` after `break`", "expected `;`");
        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_BREAK;
        stmt->span = bspan;
        return stmt;
    }

    if (match(p, TOKEN_CONTINUE)) {
        Span cspan = p->previous.span;
        consume(p, TOKEN_SEMICOLON, "expected `;` after `continue`", "expected `;`");
        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_CONTINUE;
        stmt->span = cspan;
        return stmt;
    }

    if (match(p, TOKEN_RETURN)) {
        Span ret_span = p->previous.span;
        AstExpr *val = NULL;
        if (!check(p, TOKEN_SEMICOLON)) {
            val = parse_expression(p);
        }
        consume(p, TOKEN_SEMICOLON, "expected `;` after return statement", "expected `;`");

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_RETURN;
        stmt->span = ret_span;
        stmt->return_stmt.value = val;
        return stmt;
    }

    if (match(p, TOKEN_GOTO)) {
        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_GOTO;
        stmt->span = p->previous.span;
        if (match(p, TOKEN_STAR)) {   // gcc's `goto *p;`, to the label whose address `p` holds
            stmt->jump.target = parse_expression(p);
        } else {
            if (check(p, TOKEN_IDENTIFIER)) {
                stmt->jump.label = intern_slice(p->interner, p->current.start, (size_t)p->current.length);
                stmt->span = p->current.span;
            }
            consume(p, TOKEN_IDENTIFIER, "expected a label or `*` after `goto`", "expected a name");
        }
        consume(p, TOKEN_SEMICOLON, "expected `;` after `goto`", "expected `;`");
        return stmt;
    }

    Span expr_span = p->current.span;
    AstExpr *expr = parse_expression(p);
    if (expr->kind == EXPR_IDENT && match(p, TOKEN_COLON)) {   // `label: statement`
        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_LABEL;
        stmt->span = expr_span;
        stmt->jump.label = expr->ident;
        if (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_CASE) && !check(p, TOKEN_DEFAULT)) {
            stmt->jump.body = parse_statement(p);
        }
        return stmt;
    }
    consume(p, TOKEN_SEMICOLON, "expected `;` after expression", "expected `;`");

    AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
    stmt->kind = STMT_EXPR;
    stmt->span = expr_span;
    stmt->expr_stmt.expr = expr;
    return stmt;
}

// ============================================================================
// 5. TOP-LEVEL DECLARATIONS (Typedefs, Structs, Functions & Globals)
// ============================================================================

// Struct definitions met inside a declaration become declarations of their own
static void flush_pending(Parser *p, ArenaVec *out) {
    AstDecl **pending = p->pending.data;
    for (size_t i = 0; i < p->pending.len; i++) {
        ARENA_VEC_PUSH(p->arena, *out, AstDecl *) = pending[i];
    }
    p->pending.len = 0;
}

static AstDecl *new_decl(Parser *p, AstDeclKind kind, const DeclName *name) {
    AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
    decl->kind = kind;
    decl->name = name->name;
    decl->span = name->span;
    return decl;
}

// One declaration at file scope, which may declare several names (`int a, *b;`), or a
// function definition. Its declarations go to `out`.
static void parse_external_declaration(Parser *p, ArenaVec *out) {
    if (match(p, TOKEN_SEMICOLON)) return;   // A stray `;`, as in `void f(void) { ... };`, which gcc accepts
    if (is_static_assert(p->current)) {
        parse_static_assert(p);
        flush_pending(p, out);
        return;
    }
    DeclSpecs specs;
    p->is_noreturn = false;
    p->init_attrs = (AstInitAttrs){0};
    p->has_volatile = p->in_typedef;
    parse_decl_specs(p, &specs);
    // Those before the declarators are for all of them; each one's own are only for it
    AstInitAttrs spec_init = p->init_attrs;
    flush_pending(p, out);
    if (match(p, TOKEN_SEMICOLON)) {   // `struct T { ... };` or `struct T;`
        warn_ignored_attributes(p, specs.attrs, false, PACKED_PLACEMENT);
        return;
    }

    for (bool first = true;; first = false) {
        DeclName name = { .span = p->current.span };
        p->init_attrs = spec_init;
        AstType *type = parse_declarator(p, specs.type, &name, DECLARATOR_NAMED);
        InternedStr asm_name = parse_asm_label(p);
        AstAttr *attrs = specs.attrs;
        p->saw_transparent = false;
        parse_attributes(p, &attrs);
        bool is_transparent = p->saw_transparent;
        p->saw_transparent = false;
        type = with_mode(p, type, specs.mode);
        flush_pending(p, out);   // Structs defined in parameter lists
        if (!name.name) return;  // Reported by parse_declarator
        if (specs.is_thread_local && (specs.is_typedef || type->kind == TYPE_FUNCTION)) {
            parser_error_at(p, specs.thread_tok, specs.is_typedef ? "a typedef cannot be `__thread`"
                            : "a function cannot be `__thread`", "only variables can");
        }

        if (specs.is_typedef) {
            ARENA_VEC_PUSH(p->arena, p->typedefs, TypedefName) = (TypedefName){ name.name, false };
            AstDecl *decl = new_decl(p, DECL_TYPEDEF, &name);
            decl->type_def.target = type;
            p->in_typedef = p->in_typedef || p->has_volatile;
            // One alignment counts for a type. As in gcc, one before the name wins over
            // one after it.
            const AstAttr *before = specs.attrs;
            while (before && before->is_packed) before = before->next;
            decl->type_def.attrs = before ? specs.attrs : attrs;
            decl->type_def.is_transparent = is_transparent;
            warn_ignored_attributes(p, attrs, true, PACKED_PLACEMENT);
            ARENA_VEC_PUSH(p->arena, *out, AstDecl *) = decl;
        } else if (type->kind == TYPE_FUNCTION) {
            AstDecl *decl = new_decl(p, DECL_FUNCTION, &name);
            decl->storage = specs.storage;
            decl->asm_name = asm_name;
            decl->func.type = type;
            decl->func.is_noreturn = p->is_noreturn;
            decl->sym = p->init_attrs;
            refuse_aligned(p, attrs, "a function");
            ARENA_VEC_PUSH(p->arena, *out, AstDecl *) = decl;
            if (first && match(p, TOKEN_LBRACE)) {
                // The parameters may hide typedefs in the body
                size_t outer_names = p->typedefs.len;
                for (int i = 0; i < type->func.param_count; i++) declare_ordinary_name(p, type->func.params[i].name, false);
                decl->func.body = parse_block(p);
                p->typedefs.len = outer_names;
                decl->func.has_volatile = p->has_volatile;
                return;
            }
            if (!check(p, TOKEN_COMMA)) {
                consume(p, TOKEN_SEMICOLON, "expected `{` or `;` after function signature",
                        "expected `{` or `;`");
                return;
            }
        } else {
            AstDecl *decl = new_decl(p, DECL_VAR, &name);
            decl->storage = specs.storage;
            decl->var.type = type;
            decl->var.attrs = attrs;
            decl->var.is_thread_local = specs.is_thread_local;
            decl->sym = p->init_attrs;
            warn_ignored_attributes(p, attrs, true, PACKED_PLACEMENT);
            if (asm_name) {
                parser_error_at(p, p->previous, "`__asm__` labels are only supported on functions",
                                "remove the label");
            }
            if (match(p, TOKEN_EQUAL)) decl->var.init = parse_initializer(p);
            ARENA_VEC_PUSH(p->arena, *out, AstDecl *) = decl;
        }
        if (!match(p, TOKEN_COMMA)) break;
    }
    consume(p, TOKEN_SEMICOLON, specs.is_typedef ? "expected `;` after `typedef`" : "expected `;` after declaration",
            "expected `;`");
}

AstTranslationUnit *parse_translation_unit(Parser *p) {
    ArenaVec decls = {0};

    while (!check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        parse_external_declaration(p, &decls);
        flush_pending(p, &decls);
        ensure_progress(p, before);
    }

    AstTranslationUnit *tu = ARENA_NEW(p->arena, AstTranslationUnit);
    tu->decl_count = (int)decls.len;
    tu->decls = decls.data;
    return tu;
}

// ============================================================================
// 6. AST PRETTY-PRINTER
// ============================================================================

static void print_indent(int depth) {
    for (int i = 0; i < depth; i++) printf("  ");
}

static void print_expr(const AstExpr *e);
static void print_stmt(const AstStmt *s, int depth);

static const char *storage_prefix(AstStorage storage) {
    return storage == STORAGE_EXTERN ? "extern " : storage == STORAGE_STATIC ? "static " : "";
}

// Types print in a readable postfix form, not C's declarator syntax: `int*[3]` is an
// array of 3 pointers, `(fn(char*) -> int*)` a function, and `(fn(int) -> int)*` a
// pointer to one
static void print_type(const AstType *t) {
    if (!t) return;
    if (t->is_const) printf("const ");
    switch (t->kind) {
        case TYPE_VOID:         printf("void"); break;
        case TYPE_BOOL:         printf("_Bool"); break;
        case TYPE_CHAR:         printf("%schar", t->is_unsigned ? "unsigned " : t->is_twin ? "signed " : ""); break;
        case TYPE_SHORT:        printf("%sshort", t->is_unsigned ? "unsigned " : ""); break;
        case TYPE_INT:          printf("%sint", t->is_unsigned ? "unsigned " : ""); break;
        case TYPE_LONG:         printf("%slong%s", t->is_unsigned ? "unsigned " : "", t->is_twin ? " long" : ""); break;
        case TYPE_FLOAT:        printf("float"); break;
        case TYPE_DOUBLE:       printf("double"); break;
        case TYPE_LONG_DOUBLE:  printf("long double"); break;
        case TYPE_FLOAT128:     printf("__float128"); break;
        case TYPE_INT128:       printf("__int128"); break;
        case TYPE_STRUCT:       printf("%s %s", t->is_union ? "union" : "struct", t->struct_name); break;
        case TYPE_ENUM:         printf("enum %s", t->enum_def->tag ? t->enum_def->tag : "(anonymous)"); break;
        case TYPE_TYPEDEF_NAME: printf("%s", t->typedef_name); break;
        case TYPE_MODE:
            print_type(t->mode.base);
            printf(" mode(%d%s x%d%s)", t->mode.attr.size, t->mode.attr.is_float ? ", float" : "", t->mode.attr.count,
                   t->mode.attr.vector_size ? ", vector_size" : "");
            break;
        case TYPE_TYPEOF:
            printf("typeof(");
            if (t->type_of.type) print_type(t->type_of.type);
            else print_expr(t->type_of.expr);
            printf(")");
            break;
        case TYPE_POINTER:      print_type(t->pointee); printf("*"); break;
        case TYPE_ARRAY:
            print_type(t->array.elem);
            printf("[");
            print_expr(t->array.length);
            printf("]");
            break;
        case TYPE_FUNCTION:
            printf("(fn(");
            for (int i = 0; i < t->func.param_count; i++) {
                if (i > 0) printf(", ");
                print_type(t->func.params[i].type);
                if (t->func.params[i].name) printf(" %s", t->func.params[i].name);
            }
            if (t->func.is_variadic) printf(t->func.param_count ? ", ..." : "...");
            printf(") -> ");
            print_type(t->func.ret);
            printf(")");
            break;
    }
}

static void print_designator(const AstDesignator *steps, int count, bool leading_dot) {
    for (int i = 0; i < count; i++) {
        if (steps[i].field) {
            printf("%s%s", i > 0 || leading_dot ? "." : "", steps[i].field);
        } else {
            printf("[");
            print_expr(steps[i].index);
            printf("]");
        }
    }
}

static void print_expr(const AstExpr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_INT_LIT:    printf("%lld", e->int_val); break;
        case EXPR_FLOAT_LIT:  printf("%g", e->float_val); break;
        case EXPR_CHAR_LIT:   printf("'%c'", e->char_val >= 32 ? e->char_val : '?'); break;
        case EXPR_STRING_LIT: printf("\"%s\"", e->str_val); break;
        case EXPR_IDENT:      printf("%s", e->ident); break;
        case EXPR_UNARY:
            printf("(%s", e->unary.op == TOKEN_STAR ? "*" :
                          e->unary.op == TOKEN_AMPERSAND ? "&" :
                          e->unary.op == TOKEN_MINUS ? "-" :
                          e->unary.op == TOKEN_PLUS ? "+" :
                          e->unary.op == TOKEN_TILDE ? "~" : "!");
            print_expr(e->unary.operand);
            printf(")");
            break;
        case EXPR_LABEL_ADDR:
            printf("&&%s", e->ident);
            break;
        case EXPR_COMPLEX_PART:
            printf("(%s ", e->int_lit_flags & LIT_IMAGINARY ? "__imag__" : "__real__");
            print_expr(e->unary.operand);
            printf(")");
            break;
        case EXPR_INC_DEC: {
            const char *op = e->inc_dec.op == TOKEN_PLUS_PLUS ? "++" : "--";
            printf("(%s", e->inc_dec.is_prefix ? op : "");
            print_expr(e->inc_dec.target);
            printf("%s)", e->inc_dec.is_prefix ? "" : op);
            break;
        }
        case EXPR_BINARY:
            printf("(");
            print_expr(e->binary.lhs);
            printf(" %.*s ", e->span.length, e->span.start);
            print_expr(e->binary.rhs);
            printf(")");
            break;
        case EXPR_CONDITIONAL:
            printf("(");
            print_expr(e->conditional.cond);
            printf(" ? ");
            print_expr(e->conditional.then_expr);
            printf(" : ");
            print_expr(e->conditional.else_expr);
            printf(")");
            break;
        case EXPR_ASSIGN:
            printf("(");
            print_expr(e->assign.target);
            printf(" %.*s ", e->span.length, e->span.start);
            print_expr(e->assign.value);
            printf(")");
            break;
        case EXPR_CALL:
            print_expr(e->call.callee);
            printf("(");
            for (int i = 0; i < e->call.arg_count; i++) {
                if (i > 0) printf(", ");
                print_expr(e->call.args[i]);
            }
            printf(")");
            break;
        case EXPR_MEMBER:
            print_expr(e->member.object);
            printf("%s%s", e->member.is_arrow ? "->" : ".", e->member.field);
            break;
        case EXPR_INDEX:
            print_expr(e->index.array);
            printf("[");
            print_expr(e->index.index);
            printf("]");
            break;
        case EXPR_VA_ARG:
            printf("va_arg(");
            print_expr(e->va_arg.ap);
            printf(", ");
            print_type(e->va_arg.type);
            printf(")");
            break;
        case EXPR_CAST:
            printf("((");
            print_type(e->cast.type);
            printf(")");
            print_expr(e->cast.operand);
            printf(")");
            break;
        case EXPR_SIZEOF:
            printf("sizeof(");
            if (e->size_of.is_alignof) printf("alignof ");
            if (e->size_of.type) print_type(e->size_of.type);
            else print_expr(e->size_of.operand);
            printf(")");
            break;
        case EXPR_OFFSETOF:
            printf("offsetof(");
            print_type(e->offset_of.type);
            printf(", ");
            print_designator(e->offset_of.steps, e->offset_of.step_count, false);
            printf(")");
            break;
        case EXPR_GENERIC:
            printf("_Generic(");
            print_expr(e->generic.operand);
            for (int i = 0; i < e->generic.count; i++) {
                printf(", ");
                if (e->generic.cases[i].type) print_type(e->generic.cases[i].type);
                else printf("default");
                printf(": ");
                print_expr(e->generic.cases[i].value);
            }
            printf(")");
            break;
        case EXPR_STMT:
            printf("({\n");
            for (int i = 0; i < e->stmt->block.stmt_count; i++) print_stmt(e->stmt->block.stmts[i], 2);
            printf("  })");
            break;
        case EXPR_COMPOUND:
            printf("(");
            print_type(e->compound.type);
            printf(")");
            print_expr(e->compound.init);
            break;
        case EXPR_INIT_LIST:
            printf("{");
            for (int i = 0; i < e->init_list.count; i++) {
                const AstInitItem *item = &e->init_list.items[i];
                if (i > 0) printf(", ");
                print_designator(item->steps, item->step_count, true);
                if (item->step_count > 0) printf(" = ");
                print_expr(item->value);
            }
            printf("}");
            break;
    }
}

// A struct, union or enum definition
static void print_tag_decl(const AstDecl *d, int depth) {
    if (d->kind == DECL_STATIC_ASSERT) {
        print_indent(depth);
        printf("StaticAssert: ");
        print_expr(d->static_assert_decl.cond);
        printf("\n");
        return;
    }
    print_indent(depth);
    if (d->kind == DECL_ENUM) {
        printf("EnumDecl `%s` {\n", d->name ? d->name : "(anonymous)");
        for (int i = 0; i < d->enum_def->count; i++) {
            const AstEnumerator *item = &d->enum_def->items[i];
            print_indent(depth + 1);
            printf("%s", item->name);
            if (item->value) {
                printf(" = ");
                print_expr(item->value);
            }
            printf(",\n");
        }
        print_indent(depth);
        printf("}\n");
        return;
    }
    printf("%s `%s` {\n", d->struct_decl.is_union ? "UnionDecl" : "StructDecl", d->name);
    for (int f = 0; f < d->struct_decl.field_count; f++) {
        const AstField *fd = &d->struct_decl.fields[f];
        print_indent(depth + 1);
        print_type(fd->type);
        if (fd->name) printf(" %s", fd->name);
        if (fd->bit_width) {
            printf(" : ");
            print_expr(fd->bit_width);
        }
        printf(";\n");
    }
    print_indent(depth);
    printf("}\n");
}

static void print_stmt(const AstStmt *s, int depth) {
    if (!s) return;
    switch (s->kind) {
        case STMT_TAGS:
            for (int i = 0; i < s->tags.decl_count; i++) print_tag_decl(s->tags.decls[i], depth);
            break;
        case STMT_BLOCK:
            print_indent(depth); printf("Block {\n");
            for (int i = 0; i < s->block.stmt_count; i++) {
                print_stmt(s->block.stmts[i], depth + 1);
            }
            print_indent(depth); printf("}\n");
            break;
        case STMT_VAR_DECL:
            print_indent(depth);
            printf("VarDecl: %s", s->var_decl.is_static ? "static " : s->var_decl.is_extern ? "extern "
                                  : s->var_decl.is_typedef ? "typedef " : "");
            print_type(s->var_decl.type);
            printf(" %s", s->var_decl.name);
            if (s->var_decl.init) {
                printf(" = ");
                print_expr(s->var_decl.init);
            }
            printf("\n");
            break;
        case STMT_IF:
            print_indent(depth); printf("If (");
            print_expr(s->if_stmt.cond); printf(")\n");
            print_stmt(s->if_stmt.then_branch, depth + 1);
            if (s->if_stmt.else_branch) {
                print_indent(depth); printf("Else\n");
                print_stmt(s->if_stmt.else_branch, depth + 1);
            }
            break;
        case STMT_WHILE:
            print_indent(depth); printf(s->while_stmt.is_do ? "DoWhile (" : "While (");
            print_expr(s->while_stmt.cond); printf(")\n");
            print_stmt(s->while_stmt.body, depth + 1);
            break;
        case STMT_FOR:
            print_indent(depth); printf("For\n");
            if (s->for_stmt.init) print_stmt(s->for_stmt.init, depth + 1);
            if (s->for_stmt.cond) {
                print_indent(depth + 1); printf("Cond: "); print_expr(s->for_stmt.cond); printf("\n");
            }
            if (s->for_stmt.step) {
                print_indent(depth + 1); printf("Step: "); print_expr(s->for_stmt.step); printf("\n");
            }
            print_stmt(s->for_stmt.body, depth + 1);
            break;
        case STMT_SWITCH:
            print_indent(depth); printf("Switch (");
            print_expr(s->switch_stmt.cond); printf(") {\n");
            for (int c = 0; c < s->switch_stmt.case_count; c++) {
                print_indent(depth + 1);
                if (s->switch_stmt.cases[c].is_default) printf("default:\n");
                else {
                    printf("case ");
                    print_expr(s->switch_stmt.cases[c].value);
                    printf(":\n");
                }
                for (int j = 0; j < s->switch_stmt.cases[c].stmt_count; j++) {
                    print_stmt(s->switch_stmt.cases[c].stmts[j], depth + 2);
                }
            }
            print_indent(depth); printf("}\n");
            break;
        case STMT_BREAK:
            print_indent(depth); printf("Break\n");
            break;
        case STMT_GOTO:
            print_indent(depth); printf("Goto %s\n", s->jump.label ? s->jump.label : "*");
            break;
        case STMT_LABEL:
            print_indent(depth); printf("Label %s:\n", s->jump.label);
            if (s->jump.body) print_stmt(s->jump.body, depth);
            break;
        case STMT_CONTINUE:
            print_indent(depth); printf("Continue\n");
            break;
        case STMT_RETURN:
            print_indent(depth); printf("Return");
            if (s->return_stmt.value) {
                printf(" ");
                print_expr(s->return_stmt.value);
            }
            printf("\n");
            break;
        case STMT_ASM:
            print_indent(depth);
            printf("Asm: \"%.*s\" (%d outputs, %d inputs)\n", (int)s->asm_stmt.tmpl->str_len, s->asm_stmt.tmpl->str_val,
                   s->asm_stmt.output_count, s->asm_stmt.operand_count - s->asm_stmt.output_count);
            break;
        case STMT_EXPR:
            print_indent(depth); printf("ExprStmt: ");
            print_expr(s->expr_stmt.expr);
            printf("\n");
            break;
    }
}

void ast_print(const AstTranslationUnit *tu) {
    for (int i = 0; i < tu->decl_count; i++) {
        const AstDecl *d = tu->decls[i];
        if (d->kind == DECL_TYPEDEF) {
            printf("Typedef `%s` = ", d->name);
            print_type(d->type_def.target);
            printf(";\n\n");
        } else if (d->kind == DECL_STRUCT || d->kind == DECL_ENUM || d->kind == DECL_STATIC_ASSERT) {
            print_tag_decl(d, 0);
            printf("\n");
        } else if (d->kind == DECL_VAR) {
            printf("%sGlobalVar `%s`: ", storage_prefix(d->storage), d->name);
            print_type(d->var.type);
            if (d->var.init) {
                printf(" = ");
                print_expr(d->var.init);
            }
            printf(";\n\n");
        } else if (d->kind == DECL_FUNCTION) {
            printf("%sFuncDecl `%s`: ", storage_prefix(d->storage), d->name);
            print_type(d->func.type);
            if (d->asm_name) printf(" asm(\"%s\")", d->asm_name);
            printf("\n");
            if (d->func.body) {
                print_stmt(d->func.body, 1);
            }
            printf("\n");
        }
    }
}
