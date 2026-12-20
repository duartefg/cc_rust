#include "ast.h"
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
    if (p->panic_mode) return;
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

void parser_init(Parser *p, Preprocessor *pp, Arena *arena,
                 StringInterner *interner, DiagEngine *diag) {
    memset(p, 0, sizeof(Parser));
    p->pp = pp;
    p->arena = arena;
    p->interner = interner;
    p->diag = diag;
    // `va_list` is built in (see typeck), so `#include <stdarg.h>` is not required
    p->typedefs[p->typedef_count++] = intern_slice(interner, "va_list", 7);
    advance(p);
}

// ============================================================================
// 2. TYPE SPECIFIER & ARRAY DECLARATOR PARSING
// ============================================================================

static bool is_typedef_name(const Parser *p, Token tok) {
    if (tok.type != TOKEN_IDENTIFIER) return false;
    InternedStr name = intern_slice(p->interner, tok.start, (size_t)tok.length);
    for (int i = 0; i < p->typedef_count; i++) {
        if (p->typedefs[i] == name) return true;
    }
    return false;
}

static bool is_type_start(const Parser *p) {
    switch (p->current.type) {
        case TOKEN_CONST:
        case TOKEN_VOID:
        case TOKEN_CHAR_KW:
        case TOKEN_INT:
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

static AstType *parse_type(Parser *p) {
    bool is_const = match(p, TOKEN_CONST);

    AstType *type = ARENA_NEW(p->arena, AstType);
    type->is_const = is_const;

    if (match(p, TOKEN_VOID)) {
        type->kind = TYPE_VOID;
    } else if (match(p, TOKEN_CHAR_KW)) {
        type->kind = TYPE_CHAR;
    } else if (match(p, TOKEN_INT)) {
        type->kind = TYPE_INT;
    } else if (match(p, TOKEN_FLOAT)) {
        type->kind = TYPE_FLOAT;
    } else if (match(p, TOKEN_DOUBLE)) {
        type->kind = TYPE_DOUBLE;
    } else if (match(p, TOKEN_STRUCT)) {
        if (!consume(p, TOKEN_IDENTIFIER, "expected struct tag name after `struct`", "expected identifier")) {
            return type;
        }
        type->kind = TYPE_STRUCT;
        type->struct_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
    } else if (is_typedef_name(p, p->current)) {
        advance(p);
        type->kind = TYPE_TYPEDEF_NAME;
        type->typedef_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
    } else {
        parser_error_at(p, p->current, "expected type specifier", "expected a type here");
        type->kind = TYPE_INT;
        return type;
    }

    while (match(p, TOKEN_STAR)) {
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
    arr->array.elem = parse_array_suffixes(p, base);
    arr->array.length = count;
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

static char decode_char_token(Token tok) {
    if (tok.length >= 4 && tok.start[1] == '\\') {
        switch (tok.start[2]) {
            case 'n':  return '\n';
            case 't':  return '\t';
            case 'r':  return '\r';
            case '0':  return '\0';
            case '\\': return '\\';
            case '\'': return '\'';
            default:   return tok.start[2];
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
            expr->int_val = strtoll(buf, NULL, 0);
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
        AstExpr *inner = parse_expression(p);
        consume(p, TOKEN_RPAREN, "unclosed parenthesized expression", "expected `)` here");
        return inner;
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
        AstExpr *temp_args[64];
        int count = 0;

        if (!check(p, TOKEN_RPAREN)) {
            do {
                if (count < 64) {
                    temp_args[count++] = parse_expression(p);
                }
            } while (match(p, TOKEN_COMMA));
        }
        consume(p, TOKEN_RPAREN, "expected `)` after function arguments", "expected `)`");

        AstExpr *call = ARENA_NEW(p->arena, AstExpr);
        call->kind = EXPR_CALL;
        call->span = op.span;
        call->call.callee = lhs;
        call->call.arg_count = count;
        if (count > 0) {
            call->call.args = ARENA_ARRAY(p->arena, AstExpr *, (size_t)count);
            memcpy(call->call.args, temp_args, sizeof(AstExpr *) * (size_t)count);
        }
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

static AstExpr *parse_expression_prec(Parser *p, Precedence min_prec) {
    AstExpr *lhs = parse_prefix(p);

    while (min_prec <= get_infix_precedence(p->current.type)) {
        advance(p);
        lhs = parse_infix(p, lhs);
    }

    return lhs;
}

// ============================================================================
// 4. STATEMENTS & BLOCKS
// ============================================================================

static AstStmt *parse_statement(Parser *p);

static AstStmt *parse_block(Parser *p) {
    Token lbrace = p->previous;
    AstStmt *temp_stmts[256];
    int count = 0;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        if (count < 256) {
            temp_stmts[count++] = parse_statement(p);
        }
        ensure_progress(p, before);
    }
    consume(p, TOKEN_RBRACE, "unclosed block `{`", "expected `}` to close block");

    AstStmt *blk = ARENA_NEW(p->arena, AstStmt);
    blk->kind = STMT_BLOCK;
    blk->span = lbrace.span;
    blk->block.stmt_count = count;
    if (count > 0) {
        blk->block.stmts = ARENA_ARRAY(p->arena, AstStmt *, (size_t)count);
        memcpy(blk->block.stmts, temp_stmts, sizeof(AstStmt *) * (size_t)count);
    }
    return blk;
}

static AstStmt *parse_statement(Parser *p) {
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

        AstSwitchCase temp_cases[64];
        int ccount = 0;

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
                    val = strtoll(buf, NULL, 0);
                    if (neg) val = -val;
                } else if (match(p, TOKEN_CHAR)) {
                    val = (unsigned char)decode_char_token(p->previous);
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

            AstStmt *arm_stmts[128];
            int scount = 0;
            while (!check(p, TOKEN_CASE) && !check(p, TOKEN_DEFAULT) &&
                   !check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
                unsigned long before = p->tokens_consumed;
                if (scount < 128) {
                    arm_stmts[scount++] = parse_statement(p);
                }
                ensure_progress(p, before);
            }

            if (ccount < 64) {
                temp_cases[ccount].is_default = is_def;
                temp_cases[ccount].case_val = val;
                temp_cases[ccount].span = arm_span;
                temp_cases[ccount].stmt_count = scount;
                if (scount > 0) {
                    temp_cases[ccount].stmts = ARENA_ARRAY(p->arena, AstStmt *, (size_t)scount);
                    memcpy(temp_cases[ccount].stmts, arm_stmts, sizeof(AstStmt *) * (size_t)scount);
                } else {
                    temp_cases[ccount].stmts = NULL;
                }
                ccount++;
            }
        }

        consume(p, TOKEN_RBRACE, "unclosed `switch` body", "expected `}`");

        AstStmt *stmt = ARENA_NEW(p->arena, AstStmt);
        stmt->kind = STMT_SWITCH;
        stmt->span = sw_span;
        stmt->switch_stmt.cond = cond;
        stmt->switch_stmt.case_count = ccount;
        if (ccount > 0) {
            stmt->switch_stmt.cases = ARENA_ARRAY(p->arena, AstSwitchCase, (size_t)ccount);
            memcpy(stmt->switch_stmt.cases, temp_cases, sizeof(AstSwitchCase) * (size_t)ccount);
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

static void parse_param_list(Parser *p, AstField *temp_params, int *out_count, bool *out_variadic) {
    int pcount = 0;
    *out_variadic = false;
    if (!check(p, TOKEN_RPAREN)) {
        do {
            if (match(p, TOKEN_ELLIPSIS)) {
                if (pcount == 0) {
                    parser_error_at(p, p->previous,
                                    "a variadic function needs at least one named parameter before `...`",
                                    "`...` cannot be the first parameter");
                }
                *out_variadic = true;
                break;
            }
            AstType *ptype = parse_type(p);
            // `f(void)`: no parameters
            if (pcount == 0 && ptype->kind == TYPE_VOID && check(p, TOKEN_RPAREN)) break;
            consume(p, TOKEN_IDENTIFIER, "expected parameter name", "expected identifier");
            InternedStr pname = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
            ptype = parse_array_suffixes(p, ptype);
            if (pcount < 32) {
                temp_params[pcount++] = (AstField){ ptype, pname, p->previous.span };
            }
        } while (match(p, TOKEN_COMMA));
    }
    *out_count = pcount;
}

static AstDecl *parse_top_level_decl(Parser *p) {
    if (match(p, TOKEN_TYPEDEF)) {
        Span td_span = p->previous.span;
        AstType *target = parse_type(p);
        consume(p, TOKEN_IDENTIFIER, "expected alias name in `typedef`", "expected identifier");
        InternedStr alias = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        target = parse_array_suffixes(p, target);
        consume(p, TOKEN_SEMICOLON, "expected `;` after `typedef`", "expected `;`");

        if (p->typedef_count < 256) {
            p->typedefs[p->typedef_count++] = alias;
        }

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
            AstField temp_fields[64];
            int fcount = 0;

            while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
                unsigned long before = p->tokens_consumed;
                AstType *ftype = parse_type(p);
                consume(p, TOKEN_IDENTIFIER, "expected struct field name", "expected identifier");
                InternedStr fname = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
                Span fspan = p->previous.span;
                ftype = parse_array_suffixes(p, ftype);
                consume(p, TOKEN_SEMICOLON, "expected `;` after struct field", "expected `;`");

                if (fcount < 64) {
                    temp_fields[fcount++] = (AstField){ ftype, fname, fspan };
                }
                ensure_progress(p, before);
            }
            consume(p, TOKEN_RBRACE, "expected `}` after struct fields", "expected `}`");
            consume(p, TOKEN_SEMICOLON, "expected `;` after struct definition", "expected `;`");

            AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
            decl->kind = DECL_STRUCT;
            decl->name = type->struct_name;
            decl->span = start_span;
            decl->struct_decl.field_count = fcount;
            if (fcount > 0) {
                decl->struct_decl.fields = ARENA_ARRAY(p->arena, AstField, (size_t)fcount);
                memcpy(decl->struct_decl.fields, temp_fields, sizeof(AstField) * (size_t)fcount);
            }
            return decl;
        }

        consume(p, TOKEN_IDENTIFIER, "expected function name", "expected identifier");
        InternedStr fn_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
        Span fn_span = p->previous.span;

        consume(p, TOKEN_LPAREN, "expected `(` after function name", "expected `(`");
        AstField temp_params[32];
        int pcount = 0;
        bool variadic = false;
        parse_param_list(p, temp_params, &pcount, &variadic);
        consume(p, TOKEN_RPAREN, "expected `)` after function parameters", "expected `)`");

        AstStmt *body = NULL;
        if (match(p, TOKEN_LBRACE)) {
            body = parse_block(p);
        } else {
            consume(p, TOKEN_SEMICOLON, "expected `{` or `;` after function signature", "expected `{` or `;`");
        }

        AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
        decl->kind = DECL_FUNCTION;
        decl->name = fn_name;
        decl->span = fn_span;
        decl->func.return_type = type;
        decl->func.param_count = pcount;
        decl->func.is_variadic = variadic;
        decl->func.body = body;
        if (pcount > 0) {
            decl->func.params = ARENA_ARRAY(p->arena, AstField, (size_t)pcount);
            memcpy(decl->func.params, temp_params, sizeof(AstField) * (size_t)pcount);
        }
        return decl;
    }

    AstType *ret_type = parse_type(p);
    consume(p, TOKEN_IDENTIFIER, "expected function name", "expected identifier");
    InternedStr fn_name = intern_slice(p->interner, p->previous.start, (size_t)p->previous.length);
    Span fn_span = p->previous.span;

    consume(p, TOKEN_LPAREN, "expected `(` after function name", "expected `(`");
    AstField temp_params[32];
    int pcount = 0;
    bool variadic = false;
    parse_param_list(p, temp_params, &pcount, &variadic);
    consume(p, TOKEN_RPAREN, "expected `)` after function parameters", "expected `)`");

    AstStmt *body = NULL;
    if (match(p, TOKEN_LBRACE)) {
        body = parse_block(p);
    } else {
        consume(p, TOKEN_SEMICOLON, "expected `{` or `;` after function signature", "expected `{` or `;`");
    }

    AstDecl *decl = ARENA_NEW(p->arena, AstDecl);
    decl->kind = DECL_FUNCTION;
    decl->name = fn_name;
    decl->span = fn_span;
    decl->func.return_type = ret_type;
    decl->func.param_count = pcount;
        decl->func.is_variadic = variadic;
    decl->func.body = body;
    if (pcount > 0) {
        decl->func.params = ARENA_ARRAY(p->arena, AstField, (size_t)pcount);
        memcpy(decl->func.params, temp_params, sizeof(AstField) * (size_t)pcount);
    }
    return decl;
}

AstTranslationUnit *parse_translation_unit(Parser *p) {
    AstDecl *temp_decls[256];
    int count = 0;

    while (!check(p, TOKEN_EOF)) {
        unsigned long before = p->tokens_consumed;
        AstDecl *decl = parse_top_level_decl(p);
        if (decl && count < 256) {
            temp_decls[count++] = decl;
        }
        ensure_progress(p, before);
    }

    AstTranslationUnit *tu = ARENA_NEW(p->arena, AstTranslationUnit);
    tu->decl_count = count;
    if (count > 0) {
        tu->decls = ARENA_ARRAY(p->arena, AstDecl *, (size_t)count);
        memcpy(tu->decls, temp_decls, sizeof(AstDecl *) * (size_t)count);
    }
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
        case TYPE_CHAR:         printf("char"); break;
        case TYPE_INT:          printf("int"); break;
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
