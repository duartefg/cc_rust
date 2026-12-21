#include "ast.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ============================================================================
// 1. TOKEN HELPERS & ERROR REPORTING
// ============================================================================

static void advance(Parser *p) {
    p->tokens_consumed++;
    p->previous = p->current;
    for (;;) {
        p->current = pp_next_token(p->pp);
        if (p->current.type != TOKEN_ERROR) break;

        if (!p->panic_mode) {
            p->panic_mode = true;
            p->had_error = true;
            diag_emit(p->diag, DIAG_ERROR, p->current.span,
                      p->current.start, "lexical error");
        }
    }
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
            case TOKEN_TYPEDEF:
            case TOKEN_INT:
            case TOKEN_CHAR_KW:
            case TOKEN_SHORT:
            case TOKEN_LONG:
            case TOKEN_SIGNED:
            case TOKEN_UNSIGNED:
            case TOKEN_VOID:
            case TOKEN_FLOAT:
            case TOKEN_DOUBLE:
            case TOKEN_IF:
            case TOKEN_WHILE:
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
    ARENA_VEC_PUSH(arena, p->typedefs, InternedStr) = intern_slice(interner, "va_list", 7);
    advance(p);
}

// ============================================================================
// 2. TYPE SPECIFIER & ARRAY DECLARATOR PARSING
// ============================================================================

static bool is_typedef_name(const Parser *p, Token tok) {
    if (tok.type != TOKEN_IDENTIFIER) return false;
    InternedStr name = intern_slice(p->interner, tok.start, (size_t)tok.length);
    const InternedStr *names = p->typedefs.data;
    for (size_t i = 0; i < p->typedefs.len; i++) {
        if (names[i] == name) return true;
    }
    return false;
}

static bool is_type_start(const Parser *p) {
    switch (p->current.type) {
        case TOKEN_CONST:
        case TOKEN_VOID:
        case TOKEN_CHAR_KW:
        case TOKEN_SHORT:
        case TOKEN_INT:
        case TOKEN_LONG:
        case TOKEN_SIGNED:
        case TOKEN_UNSIGNED:
        case TOKEN_FLOAT:
        case TOKEN_DOUBLE:
        case TOKEN_STRUCT:
            return true;
        case TOKEN_IDENTIFIER:
            return is_typedef_name(p, p->current);
        default:
            return false;
    }
}

// The words of one type specifier, which C lets appear in any order
// (`unsigned long int`, `long unsigned`, `int const`)
typedef struct {
    int n_signed, n_unsigned, n_short, n_long, n_int, n_char, n_float, n_double, n_void;
    int n_other;        // `struct T` or a typedef name, which take no other words
    Token first;        // For diagnostics
} TypeSpecWords;

// Builds the base type that the words in `w` name, or reports why they name none
static bool type_from_words(Parser *p, const TypeSpecWords *w, AstType *type) {
    int sign = w->n_signed + w->n_unsigned;
    int ints = w->n_short + w->n_long + w->n_int + w->n_char;
    type->is_unsigned = w->n_unsigned > 0;

    const char *bad = NULL;
    if (w->n_signed > 1 || w->n_unsigned > 1 || w->n_int > 1 || w->n_char > 1 ||
        w->n_short > 1 || w->n_long > 2 || w->n_float > 1 || w->n_double > 1 || w->n_void > 1) {
        bad = "duplicate type specifier";
    } else if (w->n_signed && w->n_unsigned) {
        bad = "a type cannot be both `signed` and `unsigned`";
    } else if (w->n_double && w->n_long) {
        bad = "`long double` is not supported";
    } else if (w->n_other + w->n_void + w->n_float + w->n_double > 1 ||
               ((w->n_other || w->n_void || w->n_float || w->n_double) && (sign || ints))) {
        bad = "these type specifiers cannot be combined";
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
    else if (w->n_float)  type->kind = TYPE_FLOAT;
    else if (w->n_double) type->kind = TYPE_DOUBLE;
    else if (w->n_char)   type->kind = TYPE_CHAR;
    else if (w->n_short)  type->kind = TYPE_SHORT;
    else if (w->n_long)   type->kind = TYPE_LONG;   // `long long` is the same 64-bit type
    else                  type->kind = TYPE_INT;    // `int`, `signed`, `unsigned`
    return true;
}

static AstType *parse_type(Parser *p) {
    AstType *type = ARENA_NEW(p->arena, AstType);
    TypeSpecWords w = { .first = p->current };
    int words = 0;

    for (;;) {
        if (match(p, TOKEN_CONST)) { type->is_const = true; continue; }
        TokenType t = p->current.type;
        int *count = t == TOKEN_SIGNED ? &w.n_signed : t == TOKEN_UNSIGNED ? &w.n_unsigned
                   : t == TOKEN_SHORT ? &w.n_short   : t == TOKEN_LONG ? &w.n_long
                   : t == TOKEN_INT ? &w.n_int       : t == TOKEN_CHAR_KW ? &w.n_char
                   : t == TOKEN_FLOAT ? &w.n_float   : t == TOKEN_DOUBLE ? &w.n_double
                   : t == TOKEN_VOID ? &w.n_void     : NULL;
        if (count) {
            advance(p);
            (*count)++;
            words++;
            continue;
        }
        if (t == TOKEN_STRUCT) {
            advance(p);
            if (!consume(p, TOKEN_IDENTIFIER, "expected struct tag name after `struct`", "expected identifier")) {
                type->kind = TYPE_INT;
                return type;
            }
            type->kind = TYPE_STRUCT;
            type->struct_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
            w.n_other++;
            words++;
            continue;
        }
        // A typedef name is a type only where no other specifier came first: in
        // `unsigned T;`, `T` is the name being declared
        if (words == 0 && is_typedef_name(p, p->current)) {
            advance(p);
            type->kind = TYPE_TYPEDEF_NAME;
            type->typedef_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
            w.n_other++;
            words++;
            continue;
        }
        break;
    }

    if (words == 0) {
        parser_error_at(p, p->current, "expected type specifier", "expected a type here");
        type->kind = TYPE_INT;
        return type;
    }
    if (!w.n_other && !type_from_words(p, &w, type)) return type;
    if (w.n_other > 1 || (w.n_other && words > 1)) {
        parser_error_at(p, w.first, "these type specifiers cannot be combined", "invalid type");
        return type;
    }

    int levels = 0;
    while (match(p, TOKEN_STAR)) {
        if (++levels > PARSER_MAX_NESTING) {   // The type checker recurses once per level
            nesting_error(p, p->previous.span);
            break;
        }
        AstType *ptr = ARENA_NEW(p->arena, AstType);
        ptr->kind = TYPE_POINTER;
        ptr->is_const = match(p, TOKEN_CONST);
        ptr->pointee = type;
        type = ptr;
    }

    return type;
}

static AstType *parse_array_suffixes(Parser *p, AstType *base) {
    if (!match(p, TOKEN_LBRACKET)) return base;
    consume(p, TOKEN_NUMBER, "expected constant array size inside `[...]`", "expected integer size");
    char buf[32];
    int len = p->previous.length < 31 ? p->previous.length : 31;
    memcpy(buf, p->previous.start, (size_t)len);
    buf[len] = '\0';
    int count = (int)strtol(buf, NULL, 0);
    consume(p, TOKEN_RBRACKET, "expected `]` after array size", "expected `]`");

    AstType *arr = ARENA_NEW(p->arena, AstType);
    arr->kind = TYPE_ARRAY;
    arr->array.length = count;
    if (enter_nesting(p)) {
        arr->array.elem = parse_array_suffixes(p, base);
    } else {
        arr->array.elem = base;
    }
    leave_nesting(p);
    return arr;
}

// ============================================================================
// 3. PRATT EXPRESSION PARSER
// ============================================================================

typedef enum {
    PREC_NONE = 0,
    PREC_ASSIGN,      // = += -= *= /= %= &= |= ^= <<= >>=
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
    PREC_UNARY,       // ! ~ - * &
    PREC_POSTFIX      // () [] . -> ++ --
} Precedence;

static Precedence get_infix_precedence(TokenType type) {
    switch (type) {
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

static AstExpr *parse_expression(Parser *p) {
    return parse_expression_prec(p, PREC_ASSIGN);
}

// The value of a character constant's token, e.g. `'a'`, `'\n'`, `'\xff'` or `'\033'`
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

static AstExpr *parse_prefix(Parser *p) {
    Token tok = p->current;

    if (match(p, TOKEN_NUMBER)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->span = tok.span;
        bool is_float = false;
        // Hex literals contain `f`/`F` as digits, never as a float suffix
        bool is_hex = tok.length > 1 && tok.start[0] == '0' &&
                      (tok.start[1] == 'x' || tok.start[1] == 'X');
        for (int i = 0; !is_hex && i < tok.length; i++) {
            if (tok.start[i] == '.' || tok.start[i] == 'f' || tok.start[i] == 'F') {
                is_float = true;
                break;
            }
        }
        char buf[64];
        int copy_len = tok.length < 63 ? tok.length : 63;
        memcpy(buf, tok.start, (size_t)copy_len);
        buf[copy_len] = '\0';

        if (is_float) {
            expr->kind = EXPR_FLOAT_LIT;
            expr->float_val = strtod(buf, NULL);
        } else {
            expr->kind = EXPR_INT_LIT;
            char *end = NULL;
            errno = 0;
            expr->int_val = (long long)strtoull(buf, &end, 0);
            if (errno == ERANGE) {
                parser_error_at(p, tok, "integer literal is too large",
                                "does not fit in `unsigned long`");
            }
            if (buf[0] == '0' && buf[1] != '\0') expr->int_lit_flags |= INT_LIT_NOT_DEC;
            int longs = 0;
            for (; end && *end; end++) {
                if (*end == 'u' || *end == 'U') expr->int_lit_flags |= INT_LIT_UNSIGNED;
                else if (*end == 'l' || *end == 'L') longs++;
            }
            if (longs > 0) expr->int_lit_flags |= INT_LIT_LONG;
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

        const char *raw = tok.start + 1;
        int raw_len = tok.length - 2;
        char *unescaped = arena_alloc_aligned(p->arena, (size_t)raw_len + 1, 1);
        int out_len = 0;

        for (int i = 0; i < raw_len; i++) {
            if (raw[i] == '\\' && i + 1 < raw_len) {
                i++;
                switch (raw[i]) {
                    case 'n':  unescaped[out_len++] = '\n'; break;
                    case 't':  unescaped[out_len++] = '\t'; break;
                    case 'r':  unescaped[out_len++] = '\r'; break;
                    case '0':  unescaped[out_len++] = '\0'; break;
                    case '\\': unescaped[out_len++] = '\\'; break;
                    case '"':  unescaped[out_len++] = '"';  break;
                    default:   unescaped[out_len++] = raw[i]; break;
                }
            } else {
                unescaped[out_len++] = raw[i];
            }
        }
        unescaped[out_len] = '\0';
        expr->str_val = intern_slice(p->interner, unescaped, (size_t)out_len);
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
        expr->va_arg.type = parse_type(p);
        consume(p, TOKEN_RPAREN, "expected `)` after `va_arg` type", "expected `)`");
        return expr;
    }

    if (match(p, TOKEN_IDENTIFIER)) {
        AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
        expr->kind = EXPR_IDENT;
        expr->span = tok.span;
        expr->ident = intern_slice(p->interner, tok.start, (size_t)tok.length);
        return expr;
    }

    if (match(p, TOKEN_LPAREN)) {
        // `(T)expr`: a type name right after `(` makes it a cast
        if (is_type_start(p)) {
            AstExpr *expr = ARENA_NEW(p->arena, AstExpr);
            expr->kind = EXPR_CAST;
            expr->span = tok.span;
            expr->cast.type = parse_type(p);
            consume(p, TOKEN_RPAREN, "expected `)` after the type in a cast", "expected `)` here");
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
        if (match(p, TOKEN_LPAREN)) {
            if (is_type_start(p)) {
                expr->size_of.type = parse_type(p);
                expr->size_of.type = parse_array_suffixes(p, expr->size_of.type);
            } else {
                expr->size_of.operand = parse_expression(p);
            }
            consume(p, TOKEN_RPAREN, "expected `)` after the operand of `sizeof`", "expected `)` here");
        } else {
            expr->size_of.operand = parse_expression_prec(p, PREC_UNARY);
        }
        return expr;
    }

    if (match(p, TOKEN_MINUS) || match(p, TOKEN_BANG) || match(p, TOKEN_TILDE) ||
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
        expr->kind = EXPR_POST_INC;
        expr->span = op.span;
        expr->post_inc.op = op.type;
        expr->post_inc.target = lhs;
        return expr;
    }

    if (op.type == TOKEN_LPAREN) {
        ArenaVec args = {0};
        if (!check(p, TOKEN_RPAREN)) {
            do {
                AstExpr *arg = parse_expression(p);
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
        case EXPR_UNARY:   h = expr_height(e->unary.operand); break;
        case EXPR_POST_INC: h = expr_height(e->post_inc.target); break;
        case EXPR_BINARY:  h = max_int(expr_height(e->binary.lhs), expr_height(e->binary.rhs)); break;
        case EXPR_ASSIGN:  h = max_int(expr_height(e->assign.target), expr_height(e->assign.value)); break;
        case EXPR_MEMBER:  h = expr_height(e->member.object); break;
        case EXPR_INDEX:   h = max_int(expr_height(e->index.array), expr_height(e->index.index)); break;
        case EXPR_VA_ARG:  h = expr_height(e->va_arg.ap); break;
        case EXPR_CAST:    h = expr_height(e->cast.operand); break;
        case EXPR_SIZEOF:  h = expr_height(e->size_of.operand); break;
        case EXPR_CALL:
            h = expr_height(e->call.callee);
            for (int i = 0; i < e->call.arg_count; i++) h = max_int(h, expr_height(e->call.args[i]));
            break;
        default:
            break;
    }
    e->depth = h + 1;
    if (e->depth > PARSER_MAX_NESTING) nesting_error(p, e->span);
    return e;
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

    AstExpr *lhs = finish_expr(p, parse_prefix(p));

    while (!p->too_deep && min_prec <= get_infix_precedence(p->current.type)) {
        advance(p);
        lhs = finish_expr(p, parse_infix(p, lhs));
    }

    leave_nesting(p);
    return lhs;
}

// ============================================================================
// 4. STATEMENTS & BLOCKS
// ============================================================================

static AstStmt *parse_statement(Parser *p);

static AstStmt *parse_block(Parser *p) {
    Token lbrace = p->previous;
    ArenaVec stmts = {0};

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        AstStmt *st = parse_statement(p);
        ARENA_VEC_PUSH(p->arena, stmts, AstStmt *) = st;
        ensure_progress(p, before);
    }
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
    if (enter_nesting(p)) {
        st = parse_statement_node(p);
    } else {
        st = ARENA_NEW(p->arena, AstStmt);   // Empty block standing in for the rest
        st->kind = STMT_BLOCK;
        st->span = p->current.span;
    }
    leave_nesting(p);
    return st;
}

static AstStmt *parse_statement_node(Parser *p) {
    if (match(p, TOKEN_LBRACE)) {
        return parse_block(p);
    }

    if (is_type_start(p)) {
        Span start_span = p->current.span;
        AstType *type = parse_type(p);
        consume(p, TOKEN_IDENTIFIER, "expected variable name in declaration", "expected identifier");
        InternedStr name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        type = parse_array_suffixes(p, type);

        AstExpr *init = NULL;
        if (match(p, TOKEN_EQUAL)) {
            init = parse_expression(p);
        }
        consume(p, TOKEN_SEMICOLON, "expected `;` after variable declaration", "expected `;`");

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_VAR_DECL;
        stmt->span = start_span;
        stmt->var_decl.type = type;
        stmt->var_decl.name = name;
        stmt->var_decl.init = init;
        return stmt;
    }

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

    if (match(p, TOKEN_FOR)) {
        Span for_span = p->previous.span;
        consume(p, TOKEN_LPAREN, "expected `(` after `for`", "expected `(`");

        AstStmt *init = NULL;
        if (!match(p, TOKEN_SEMICOLON)) {
            if (is_type_start(p)) {
                init = parse_statement(p);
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

        ArenaVec cases = {0};

        while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
            bool is_def = false;
            long long val = 0;
            Span arm_span = p->current.span;

            if (match(p, TOKEN_CASE)) {
                bool neg = match(p, TOKEN_MINUS);
                if (match(p, TOKEN_NUMBER)) {
                    char buf[32];
                    int len = p->previous.length < 31 ? p->previous.length : 31;
                    memcpy(buf, p->previous.start, (size_t)len);
                    buf[len] = '\0';
                    // The bits of the value; the type checker converts it to the
                    // promoted type of the `switch` condition
                    val = (long long)strtoull(buf, NULL, 0);
                    if (neg) val = (long long)(0ULL - (unsigned long long)val);
                } else if (match(p, TOKEN_CHAR)) {
                    val = (signed char)decode_char_token(p->previous);
                } else {
                    parser_error_at(p, p->current, "expected integer or character constant after `case`", "expected constant");
                }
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
                .case_val = val,
                .span = arm_span,
                .stmt_count = (int)arm.len,
                .stmts = arm.data
            };
        }

        consume(p, TOKEN_RBRACE, "unclosed `switch` body", "expected `}`");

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

    Span expr_span = p->current.span;
    AstExpr *expr = parse_expression(p);
    consume(p, TOKEN_SEMICOLON, "expected `;` after expression", "expected `;`");

    AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
    stmt->kind = STMT_EXPR;
    stmt->span = expr_span;
    stmt->expr_stmt.expr = expr;
    return stmt;
}

// ============================================================================
// 5. TOP-LEVEL DECLARATIONS (Typedefs, Structs & Functions)
// ============================================================================

static void parse_param_list(Parser *p, ArenaVec *params, bool *out_variadic) {
    *out_variadic = false;
    if (!check(p, TOKEN_RPAREN)) {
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
            AstType *ptype = parse_type(p);
            // `f(void)`: no parameters
            if (params->len == 0 && ptype->kind == TYPE_VOID && check(p, TOKEN_RPAREN)) break;
            consume(p, TOKEN_IDENTIFIER, "expected parameter name", "expected identifier");
            InternedStr pname = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
            ptype = parse_array_suffixes(p, ptype);
            ARENA_VEC_PUSH(p->arena, *params, AstField) = (AstField){ ptype, pname, p->previous.span };
        } while (match(p, TOKEN_COMMA));
    }
}

// After the type at the start of a top-level declaration: `name(params) { ... }` (or
// `;`) is a function, and `name;`, `name[N];` or `name = constant;` a global variable.
static AstDecl *parse_function_or_global(Parser *p, AstType *type) {
    consume(p, TOKEN_IDENTIFIER, "expected a function or variable name", "expected identifier");
    InternedStr name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
    Span name_span = p->previous.span;

    if (!check(p, TOKEN_LPAREN)) {
        AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
        decl->kind = DECL_VAR;
        decl->name = name;
        decl->span = name_span;
        decl->var.type = parse_array_suffixes(p, type);
        if (match(p, TOKEN_EQUAL)) {
            decl->var.init = parse_expression(p);
        }
        consume(p, TOKEN_SEMICOLON, "expected `;` after global variable", "expected `;`");
        return decl;
    }

    consume(p, TOKEN_LPAREN, "expected `(` after function name", "expected `(`");
    ArenaVec params = {0};
    bool variadic = false;
    parse_param_list(p, &params, &variadic);
    consume(p, TOKEN_RPAREN, "expected `)` after function parameters", "expected `)`");

    AstStmt *body = NULL;
    if (match(p, TOKEN_LBRACE)) {
        body = parse_block(p);
    } else {
        consume(p, TOKEN_SEMICOLON, "expected `{` or `;` after function signature", "expected `{` or `;`");
    }

    AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
    decl->kind = DECL_FUNCTION;
    decl->name = name;
    decl->span = name_span;
    decl->func.return_type = type;
    decl->func.param_count = (int)params.len;
    decl->func.is_variadic = variadic;
    decl->func.body = body;
    decl->func.params = params.data;
    return decl;
}

static AstDecl *parse_top_level_decl(Parser *p) {
    if (match(p, TOKEN_TYPEDEF)) {
        Span td_span = p->previous.span;
        AstType *target = parse_type(p);
        consume(p, TOKEN_IDENTIFIER, "expected alias name in `typedef`", "expected identifier");
        InternedStr alias = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        target = parse_array_suffixes(p, target);
        consume(p, TOKEN_SEMICOLON, "expected `;` after `typedef`", "expected `;`");

        ARENA_VEC_PUSH(p->arena, p->typedefs, InternedStr) = alias;

        AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
        decl->kind = DECL_TYPEDEF;
        decl->name = alias;
        decl->span = td_span;
        decl->typedef_target = target;
        return decl;
    }

    if (check(p, TOKEN_STRUCT)) {
        Span start_span = p->current.span;
        AstType *type = parse_type(p);

        if (type->kind == TYPE_STRUCT && match(p, TOKEN_LBRACE)) {
            ArenaVec fields = {0};

            while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
                unsigned long before = p->tokens_consumed;
                AstType *ftype = parse_type(p);
                consume(p, TOKEN_IDENTIFIER, "expected struct field name", "expected identifier");
                InternedStr fname = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
                Span fspan = p->previous.span;
                ftype = parse_array_suffixes(p, ftype);
                consume(p, TOKEN_SEMICOLON, "expected `;` after struct field", "expected `;`");

                ARENA_VEC_PUSH(p->arena, fields, AstField) = (AstField){ ftype, fname, fspan };
                ensure_progress(p, before);
            }
            consume(p, TOKEN_RBRACE, "expected `}` after struct fields", "expected `}`");
            consume(p, TOKEN_SEMICOLON, "expected `;` after struct definition", "expected `;`");

            AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
            decl->kind = DECL_STRUCT;
            decl->name = type->struct_name;
            decl->span = start_span;
            decl->struct_decl.field_count = (int)fields.len;
            decl->struct_decl.fields = fields.data;
            return decl;
        }

        return parse_function_or_global(p, type);
    }

    AstType *type = parse_type(p);
    return parse_function_or_global(p, type);
}

AstTranslationUnit *parse_translation_unit(Parser *p) {
    ArenaVec decls = {0};

    while (!check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        AstDecl *decl = parse_top_level_decl(p);
        if (decl) ARENA_VEC_PUSH(p->arena, decls, AstDecl *) = decl;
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

static void print_type(const AstType *t) {
    if (!t) return;
    if (t->is_const) printf("const ");
    switch (t->kind) {
        case TYPE_VOID:         printf("void"); break;
        case TYPE_CHAR:         printf("%schar", t->is_unsigned ? "unsigned " : ""); break;
        case TYPE_SHORT:        printf("%sshort", t->is_unsigned ? "unsigned " : ""); break;
        case TYPE_INT:          printf("%sint", t->is_unsigned ? "unsigned " : ""); break;
        case TYPE_LONG:         printf("%slong", t->is_unsigned ? "unsigned " : ""); break;
        case TYPE_FLOAT:        printf("float"); break;
        case TYPE_DOUBLE:       printf("double"); break;
        case TYPE_STRUCT:       printf("struct %s", t->struct_name); break;
        case TYPE_TYPEDEF_NAME: printf("%s", t->typedef_name); break;
        case TYPE_POINTER:      print_type(t->pointee); printf("*"); break;
        case TYPE_ARRAY:        print_type(t->array.elem); printf("[%d]", t->array.length); break;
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
                          e->unary.op == TOKEN_TILDE ? "~" : "!");
            print_expr(e->unary.operand);
            printf(")");
            break;
        case EXPR_POST_INC:
            printf("(");
            print_expr(e->post_inc.target);
            printf("%s)", e->post_inc.op == TOKEN_PLUS_PLUS ? "++" : "--");
            break;
        case EXPR_BINARY:
            printf("(");
            print_expr(e->binary.lhs);
            printf(" %.*s ", e->span.length, e->span.start);
            print_expr(e->binary.rhs);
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
            if (e->size_of.type) print_type(e->size_of.type);
            else print_expr(e->size_of.operand);
            printf(")");
            break;
    }
}

static void print_stmt(const AstStmt *s, int depth) {
    if (!s) return;
    switch (s->kind) {
        case STMT_BLOCK:
            print_indent(depth); printf("Block {\n");
            for (int i = 0; i < s->block.stmt_count; i++) {
                print_stmt(s->block.stmts[i], depth + 1);
            }
            print_indent(depth); printf("}\n");
            break;
        case STMT_VAR_DECL:
            print_indent(depth);
            printf("VarDecl: ");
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
            print_indent(depth); printf("While (");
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
                else printf("case %lld:\n", s->switch_stmt.cases[c].case_val);
                for (int j = 0; j < s->switch_stmt.cases[c].stmt_count; j++) {
                    print_stmt(s->switch_stmt.cases[c].stmts[j], depth + 2);
                }
            }
            print_indent(depth); printf("}\n");
            break;
        case STMT_BREAK:
            print_indent(depth); printf("Break\n");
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
            print_type(d->typedef_target);
            printf(";\n\n");
        } else if (d->kind == DECL_STRUCT) {
            printf("StructDecl `%s` {\n", d->name);
            for (int f = 0; f < d->struct_decl.field_count; f++) {
                printf("  ");
                print_type(d->struct_decl.fields[f].type);
                printf(" %s;\n", d->struct_decl.fields[f].name);
            }
            printf("}\n\n");
        } else if (d->kind == DECL_VAR) {
            printf("GlobalVar `%s`: ", d->name);
            print_type(d->var.type);
            if (d->var.init) {
                printf(" = ");
                print_expr(d->var.init);
            }
            printf(";\n\n");
        } else if (d->kind == DECL_FUNCTION) {
            printf("FuncDecl `%s`(", d->name);
            for (int p = 0; p < d->func.param_count; p++) {
                if (p > 0) printf(", ");
                print_type(d->func.params[p].type);
                printf(" %s", d->func.params[p].name);
            }
            if (d->func.is_variadic) printf(", ...");
            printf(") -> ");
            print_type(d->func.return_type);
            printf("\n");
            if (d->func.body) {
                print_stmt(d->func.body, 1);
            }
            printf("\n");
        }
    }
}
