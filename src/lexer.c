#include "lexer.h"
#include <string.h>
#include <ctype.h>

void lexer_init(Lexer *lexer, const char *file, const char *source) {
    lexer->file = file;
    lexer->start = source;
    lexer->current = source;
    lexer->line = 1;
    lexer->at_bol = true;
    lexer->has_space = false;
}

// Whether `a` and `b` belong to one token when nothing is between them
static bool is_same_token(char a, char b) {
    bool is_word_a = isalnum((unsigned char)a) || a == '_', is_word_b = isalnum((unsigned char)b) || b == '_';
    if (is_word_a || is_word_b) return (is_word_a || a == '.') && (is_word_b || b == '.');
    if (!a || !b) return false;
    if (b == '=') return strchr("=!<>+-*/%&|^", a) != NULL;
    return (a == b && strchr("+-&|<>#.", a)) || (a == '-' && b == '>');
}

void lexer_join_lines(char *source) {
    enum { CODE, QUOTED, LINE_COMMENT, BLOCK_COMMENT } state = CODE;
    char quote = 0, last = 0;    // `last`: the character before, within the same line
    bool is_escaped = false;     // The next character follows a `\` in a string
    int moved = 0;               // Line ends still to be put back
    char *out = source;
    for (const char *in = source; *in; in++) {
        if (in[0] == '\r' && in[1] == '\n') continue;
        bool is_splice = in[0] == '\\' && (in[1] == '\n' || (in[1] == '\r' && in[2] == '\n'));
        if (is_splice && (state == CODE || state == QUOTED)) {
            in += in[1] == '\r' ? 2 : 1;
            moved++;
            continue;
        }
        if (is_splice) {   // Comments keep theirs
            in += in[1] == '\r' ? 2 : 1;
            *out++ = '\\';
            *out++ = '\n';
            last = 0;
            continue;
        }
        char c = *in;
        if (moved > 0 && (state == QUOTED ? c == '\n' : !is_same_token(last, c))) {
            for (; moved > 0; moved--) {
                *out++ = '\\';
                *out++ = '\n';
            }
            last = 0;
        }
        *out++ = c;
        if (c == '\n') {
            if (state != BLOCK_COMMENT) state = CODE;
            is_escaped = false;
        } else if (state == QUOTED) {
            if (!is_escaped && c == quote) {
                state = CODE;
                c = 0;   // Nothing joins the end of a string
            }
            is_escaped = !is_escaped && c == '\\';
        } else if (state == BLOCK_COMMENT) {
            if (last == '*' && c == '/') {
                state = CODE;
                c = 0;
            }
        } else if (state == CODE) {
            if (c == '"' || c == '\'') {
                state = QUOTED;
                quote = c;
            } else if (last == '/' && (c == '/' || c == '*')) {
                state = c == '/' ? LINE_COMMENT : BLOCK_COMMENT;
                c = 0;   // The `*` of `/*/` does not end it
            }
        }
        last = c;
    }
    for (; moved > 0; moved--) {
        *out++ = '\\';
        *out++ = '\n';
    }
    *out = '\0';
}

static bool is_at_end(Lexer *lexer) { return *lexer->current == '\0'; }
static char advance(Lexer *lexer) { return *lexer->current++; }
static char peek(Lexer *lexer) { return *lexer->current; }
static char peek_next(Lexer *lexer) { return is_at_end(lexer) ? '\0' : lexer->current[1]; }

static bool match(Lexer *lexer, char expected) {
    if (is_at_end(lexer) || *lexer->current != expected) return false;
    lexer->current++;
    return true;
}

static Token make_token(Lexer *lexer, TokenType type) {
    Token t;
    t.type = type;
    t.start = lexer->start;
    t.length = (int)(lexer->current - lexer->start);
    t.span = (Span){ lexer->file, t.start, t.length, lexer->line, NULL, NULL, 0, 0 };
    t.at_bol = lexer->at_bol;
    t.has_space = lexer->has_space;
    lexer->at_bol = false;
    lexer->has_space = false;
    return t;
}

static Token error_token(Lexer *lexer, const char *msg) {
    Token t;
    t.type = TOKEN_ERROR;
    t.start = msg;
    t.length = (int)strlen(msg);
    t.span = (Span){ lexer->file, lexer->start, 1, lexer->line, NULL, NULL, 0, 0 };
    t.at_bol = lexer->at_bol;
    t.has_space = lexer->has_space;
    return t;
}

bool lexer_skip_whitespace(Lexer *lexer) {
    for (;;) {
        char c = peek(lexer);
        switch (c) {
            case ' ':
            case '\r':
            case '\t':
            case '\f':
            case '\v':
                lexer->has_space = true;
                advance(lexer);
                break;
            case '\n':
                lexer->line++;
                lexer->at_bol = true;
                lexer->has_space = true;
                advance(lexer);
                break;
            case '\\':
                if (peek_next(lexer) == '\n') {
                    advance(lexer);
                    advance(lexer);
                    lexer->line++;
                } else {
                    return true;
                }
                break;
            case '/':
                if (peek_next(lexer) == '/') {
                    while (peek(lexer) != '\n' && !is_at_end(lexer)) {
                        if (peek(lexer) == '\\' && peek_next(lexer) == '\n') {   // Goes on
                            lexer->line++;
                            advance(lexer);
                        }
                        advance(lexer);
                    }
                } else if (peek_next(lexer) == '*') {
                    advance(lexer);
                    advance(lexer);
                    while (!is_at_end(lexer)) {
                        if (peek(lexer) == '\n') lexer->line++;
                        if (peek(lexer) == '*' && peek_next(lexer) == '/') {
                            advance(lexer);
                            advance(lexer);
                            break;
                        }
                        advance(lexer);
                    }
                    if (is_at_end(lexer) && !(lexer->current[-2] == '*' && lexer->current[-1] == '/')) {
                        return false;
                    }
                    lexer->has_space = true;
                } else {
                    return true;
                }
                break;
            default:
                return true;
        }
    }
}

static TokenType check_keyword(Lexer *lexer, int start, int length, const char *rest, TokenType type) {
    if (lexer->current - lexer->start == start + length &&
        memcmp(lexer->start + start, rest, length) == 0) {
        return type;
    }
    return TOKEN_IDENTIFIER;
}

static TokenType identifier_type(Lexer *lexer) {
    switch (lexer->start[0]) {
        case 'a': return check_keyword(lexer, 1, 3, "uto", TOKEN_AUTO);
        case 'b': return check_keyword(lexer, 1, 4, "reak", TOKEN_BREAK);
        case 'c':
            if (lexer->current - lexer->start > 1) {
                switch (lexer->start[1]) {
                    case 'a': return check_keyword(lexer, 2, 2, "se", TOKEN_CASE);
                    case 'h': return check_keyword(lexer, 2, 2, "ar", TOKEN_CHAR_KW);
                    case 'o':
                        if (lexer->current - lexer->start > 3 && lexer->start[2] == 'n') {
                            if (lexer->start[3] == 's') return check_keyword(lexer, 4, 1, "t", TOKEN_CONST);
                            if (lexer->start[3] == 't') return check_keyword(lexer, 4, 4, "inue", TOKEN_CONTINUE);
                        }
                        break;
                }
            }
            break;
        case 'd':
            if (lexer->current - lexer->start > 1) {
                switch (lexer->start[1]) {
                    case 'e': return check_keyword(lexer, 2, 5, "fault", TOKEN_DEFAULT);
                    case 'o':
                        if (lexer->current - lexer->start == 2) return TOKEN_DO;
                        return check_keyword(lexer, 2, 4, "uble", TOKEN_DOUBLE);
                }
            }
            break;
        case 'e':
            if (lexer->current - lexer->start > 1) {
                switch (lexer->start[1]) {
                    case 'l': return check_keyword(lexer, 2, 2, "se", TOKEN_ELSE);
                    case 'n': return check_keyword(lexer, 2, 2, "um", TOKEN_ENUM);
                    case 'x': return check_keyword(lexer, 2, 4, "tern", TOKEN_EXTERN);
                }
            }
            break;
        case 'f':
            if (lexer->current - lexer->start > 1) {
                switch (lexer->start[1]) {
                    case 'l': return check_keyword(lexer, 2, 3, "oat", TOKEN_FLOAT);
                    case 'o': return check_keyword(lexer, 2, 1, "r", TOKEN_FOR);
                }
            }
            break;
        case 'g': return check_keyword(lexer, 1, 3, "oto", TOKEN_GOTO);
        case 'i':
            if (lexer->current - lexer->start > 1) {
                switch (lexer->start[1]) {
                    case 'f': return check_keyword(lexer, 2, 0, "", TOKEN_IF);
                    case 'n': return check_keyword(lexer, 2, 1, "t", TOKEN_INT);
                }
            }
            break;
        case 'l': return check_keyword(lexer, 1, 3, "ong", TOKEN_LONG);
        case 'r':
            if (lexer->current - lexer->start > 2 && lexer->start[1] == 'e') {
                switch (lexer->start[2]) {
                    case 'g': return check_keyword(lexer, 3, 5, "ister", TOKEN_REGISTER);
                    case 't': return check_keyword(lexer, 3, 3, "urn", TOKEN_RETURN);
                }
            }
            break;
        case 's':
            if (lexer->current - lexer->start > 1) {
                switch (lexer->start[1]) {
                    case 'h': return check_keyword(lexer, 2, 3, "ort", TOKEN_SHORT);
                    case 'i':
                        if (lexer->current - lexer->start > 2) {
                            if (lexer->start[2] == 'g') return check_keyword(lexer, 3, 3, "ned", TOKEN_SIGNED);
                            if (lexer->start[2] == 'z') return check_keyword(lexer, 3, 3, "eof", TOKEN_SIZEOF);
                        }
                        break;
                    case 't':
                        if (lexer->current - lexer->start > 2) {
                            if (lexer->start[2] == 'a') return check_keyword(lexer, 3, 3, "tic", TOKEN_STATIC);
                            if (lexer->start[2] == 'r') return check_keyword(lexer, 3, 3, "uct", TOKEN_STRUCT);
                        }
                        break;
                    case 'w': return check_keyword(lexer, 2, 4, "itch", TOKEN_SWITCH);
                }
            }
            break;
        case 't': return check_keyword(lexer, 1, 6, "ypedef", TOKEN_TYPEDEF);
        case 'u':
            if (lexer->current - lexer->start > 2 && lexer->start[1] == 'n') {
                if (lexer->start[2] == 'i') return check_keyword(lexer, 3, 2, "on", TOKEN_UNION);
                if (lexer->start[2] == 's') return check_keyword(lexer, 3, 5, "igned", TOKEN_UNSIGNED);
            }
            break;
        case 'v':
            if (lexer->current - lexer->start > 2 && lexer->start[1] == 'o') {
                if (lexer->start[2] == 'i') return check_keyword(lexer, 3, 1, "d", TOKEN_VOID);
                if (lexer->start[2] == 'l') return check_keyword(lexer, 3, 5, "atile", TOKEN_VOLATILE);
            }
            break;
        case 'w': return check_keyword(lexer, 1, 4, "hile", TOKEN_WHILE);
        case '_':
            if (check_keyword(lexer, 0, 5, "_Bool", TOKEN_BOOL) == TOKEN_BOOL) return TOKEN_BOOL;
            // GNU spellings that work even in a strict C89 mode; the kernel's headers use them
            if (check_keyword(lexer, 0, 10, "__signed__", TOKEN_SIGNED) == TOKEN_SIGNED ||
                check_keyword(lexer, 0, 8, "__signed", TOKEN_SIGNED) == TOKEN_SIGNED) {
                return TOKEN_SIGNED;
            }
            if (check_keyword(lexer, 0, 9, "__const__", TOKEN_CONST) == TOKEN_CONST) return TOKEN_CONST;
            return check_keyword(lexer, 0, 7, "__const", TOKEN_CONST);
    }
    return TOKEN_IDENTIFIER;
}

static Token identifier(Lexer *lexer) {
    while (isalnum((unsigned char)peek(lexer)) || peek(lexer) == '_') advance(lexer);
    return make_token(lexer, identifier_type(lexer));
}

// A preprocessing number (C11 6.4.8): digits, letters, `_` and `.`, and a sign right
// after an exponent letter. `1_x` and `0x1e+1` are each one token; the parser decides
// whether it is a valid constant.
static Token number(Lexer *lexer) {
    for (;;) {
        char c = peek(lexer);
        char prev = lexer->current[-1];
        if ((c == '+' || c == '-') && (prev == 'e' || prev == 'E' || prev == 'p' || prev == 'P')) {
            advance(lexer);
        } else if (isalnum((unsigned char)c) || c == '_' || c == '.') {
            advance(lexer);
        } else {
            break;
        }
    }
    return make_token(lexer, TOKEN_NUMBER);
}

static Token string_literal(Lexer *lexer) {
    // A string ends at its line; lexer_join_lines has joined continued ones
    while (peek(lexer) != '"' && peek(lexer) != '\n' && !is_at_end(lexer)) {
        if (peek(lexer) == '\\' && peek_next(lexer) != '\0') advance(lexer);
        advance(lexer);
    }
    if (peek(lexer) != '"') return error_token(lexer, "Unterminated string literal.");
    advance(lexer);
    return make_token(lexer, TOKEN_STRING);
}

static Token char_literal(Lexer *lexer) {
    if (is_at_end(lexer)) return error_token(lexer, "Unterminated char literal.");
    if (peek(lexer) == '\\') {
        advance(lexer);
        if (is_at_end(lexer)) return error_token(lexer, "Unterminated escape sequence.");
        advance(lexer);
        while (peek(lexer) != '\'' && !is_at_end(lexer) && peek(lexer) != '\n') advance(lexer);
    } else {
        advance(lexer);
    }
    if (!match(lexer, '\'')) return error_token(lexer, "Expected closing single quote.");
    return make_token(lexer, TOKEN_CHAR);
}

Token lexer_next_token(Lexer *lexer) {
    if (!lexer_skip_whitespace(lexer)) {
        lexer->start = lexer->current;
        return error_token(lexer, "Unterminated block comment.");
    }

    lexer->start = lexer->current;
    if (is_at_end(lexer)) return make_token(lexer, TOKEN_EOF);

    char c = advance(lexer);
    if (isalpha((unsigned char)c) || c == '_') return identifier(lexer);
    if (isdigit((unsigned char)c)) return number(lexer);

    switch (c) {
        case '(': return make_token(lexer, TOKEN_LPAREN);
        case ')': return make_token(lexer, TOKEN_RPAREN);
        case '{': return make_token(lexer, TOKEN_LBRACE);
        case '}': return make_token(lexer, TOKEN_RBRACE);
        case '[': return make_token(lexer, TOKEN_LBRACKET);
        case ']': return make_token(lexer, TOKEN_RBRACKET);
        case ';': return make_token(lexer, TOKEN_SEMICOLON);
        case ',': return make_token(lexer, TOKEN_COMMA);
        case '?': return make_token(lexer, TOKEN_QUESTION);
        case ':': return make_token(lexer, TOKEN_COLON);
        case '~': return make_token(lexer, TOKEN_TILDE);
        case '"': return string_literal(lexer);
        case '\'': return char_literal(lexer);
        case '#': return make_token(lexer, match(lexer, '#') ? TOKEN_HASH_HASH : TOKEN_HASH);
        case '.':
            if (isdigit((unsigned char)peek(lexer))) return number(lexer);
            if (peek(lexer) == '.' && peek_next(lexer) == '.') {
                advance(lexer);
                advance(lexer);
                return make_token(lexer, TOKEN_ELLIPSIS);
            }
            return make_token(lexer, TOKEN_DOT);
        case '+':
            if (match(lexer, '+')) return make_token(lexer, TOKEN_PLUS_PLUS);
            if (match(lexer, '=')) return make_token(lexer, TOKEN_PLUS_EQUAL);
            return make_token(lexer, TOKEN_PLUS);
        case '-':
            if (match(lexer, '-')) return make_token(lexer, TOKEN_MINUS_MINUS);
            if (match(lexer, '=')) return make_token(lexer, TOKEN_MINUS_EQUAL);
            if (match(lexer, '>')) return make_token(lexer, TOKEN_ARROW);
            return make_token(lexer, TOKEN_MINUS);
        case '*': return make_token(lexer, match(lexer, '=') ? TOKEN_STAR_EQUAL : TOKEN_STAR);
        case '/': return make_token(lexer, match(lexer, '=') ? TOKEN_SLASH_EQUAL : TOKEN_SLASH);
        case '%': return make_token(lexer, match(lexer, '=') ? TOKEN_PERCENT_EQUAL : TOKEN_PERCENT);
        case '&':
            if (match(lexer, '&')) return make_token(lexer, TOKEN_AMP_AMP);
            if (match(lexer, '=')) return make_token(lexer, TOKEN_AMP_EQUAL);
            return make_token(lexer, TOKEN_AMPERSAND);
        case '|':
            if (match(lexer, '|')) return make_token(lexer, TOKEN_PIPE_PIPE);
            if (match(lexer, '=')) return make_token(lexer, TOKEN_PIPE_EQUAL);
            return make_token(lexer, TOKEN_PIPE);
        case '^': return make_token(lexer, match(lexer, '=') ? TOKEN_CARET_EQUAL : TOKEN_CARET);
        case '!': return make_token(lexer, match(lexer, '=') ? TOKEN_BANG_EQUAL : TOKEN_BANG);
        case '=': return make_token(lexer, match(lexer, '=') ? TOKEN_EQUAL_EQUAL : TOKEN_EQUAL);
        case '<':
            if (match(lexer, '<')) return make_token(lexer, match(lexer, '=') ? TOKEN_LSHIFT_EQUAL : TOKEN_LSHIFT);
            return make_token(lexer, match(lexer, '=') ? TOKEN_LT_EQUAL : TOKEN_LT);
        case '>':
            if (match(lexer, '>')) return make_token(lexer, match(lexer, '=') ? TOKEN_RSHIFT_EQUAL : TOKEN_RSHIFT);
            return make_token(lexer, match(lexer, '=') ? TOKEN_GT_EQUAL : TOKEN_GT);
    }

    // Any other character is a token of its own (C11 6.4p1), with UTF-8 continuation bytes
    while (((unsigned char)c & 0xc0) == 0xc0 && ((unsigned char)peek(lexer) & 0xc0) == 0x80) advance(lexer);
    return make_token(lexer, TOKEN_OTHER);
}
