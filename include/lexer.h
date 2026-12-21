#ifndef COMPILER_LEXER_H
#define COMPILER_LEXER_H

#include <stdbool.h>

typedef enum {
    // Punctuation & Delimiters
    TOKEN_LPAREN, TOKEN_RPAREN,
    TOKEN_LBRACE, TOKEN_RBRACE,
    TOKEN_LBRACKET, TOKEN_RBRACKET,
    TOKEN_SEMICOLON, TOKEN_COMMA,
    TOKEN_DOT, TOKEN_ELLIPSIS,
    TOKEN_QUESTION, TOKEN_COLON,
    TOKEN_HASH, TOKEN_HASH_HASH,

    // Arithmetic, Pointer & Bitwise Operators
    TOKEN_PLUS, TOKEN_PLUS_PLUS, TOKEN_PLUS_EQUAL,
    TOKEN_MINUS, TOKEN_MINUS_MINUS, TOKEN_MINUS_EQUAL,
    TOKEN_ARROW,
    TOKEN_STAR, TOKEN_STAR_EQUAL,
    TOKEN_SLASH, TOKEN_SLASH_EQUAL,
    TOKEN_PERCENT, TOKEN_PERCENT_EQUAL,
    TOKEN_AMPERSAND, TOKEN_AMP_AMP, TOKEN_AMP_EQUAL,
    TOKEN_PIPE, TOKEN_PIPE_PIPE, TOKEN_PIPE_EQUAL,
    TOKEN_CARET, TOKEN_CARET_EQUAL,
    TOKEN_TILDE,

    // Comparison & Assignment
    TOKEN_BANG, TOKEN_BANG_EQUAL,
    TOKEN_EQUAL, TOKEN_EQUAL_EQUAL,
    TOKEN_LT, TOKEN_LT_EQUAL, TOKEN_LSHIFT, TOKEN_LSHIFT_EQUAL,
    TOKEN_GT, TOKEN_GT_EQUAL, TOKEN_RSHIFT, TOKEN_RSHIFT_EQUAL,

    // Literals & Identifiers
    TOKEN_IDENTIFIER,
    TOKEN_NUMBER,
    TOKEN_CHAR,
    TOKEN_STRING,

    // C Keywords
    TOKEN_AUTO, TOKEN_BOOL, TOKEN_BREAK, TOKEN_CASE, TOKEN_CHAR_KW,
    TOKEN_CONST, TOKEN_CONTINUE, TOKEN_DEFAULT, TOKEN_DO,
    TOKEN_DOUBLE, TOKEN_ELSE, TOKEN_ENUM, TOKEN_EXTERN,
    TOKEN_FLOAT, TOKEN_FOR, TOKEN_GOTO, TOKEN_IF,
    TOKEN_INT, TOKEN_LONG, TOKEN_REGISTER, TOKEN_RETURN,
    TOKEN_SHORT, TOKEN_SIGNED, TOKEN_SIZEOF, TOKEN_STATIC,
    TOKEN_STRUCT, TOKEN_SWITCH, TOKEN_TYPEDEF, TOKEN_UNION,
    TOKEN_UNSIGNED, TOKEN_VOID, TOKEN_VOLATILE, TOKEN_WHILE,

    // Control
    TOKEN_OTHER,    // A character no other token starts with, like `\` or `@`: the
                    // preprocessor can stringize it, the parser rejects it
    TOKEN_ERROR,
    TOKEN_EOF
} TokenType;

typedef struct {
    const char *file;
    const char *start;               // Exact pointer to token start in source buffer
    int length;                      // Token character length for ^^^ underlining
    int line;
    const char *expanded_from_file;
    const char *expanded_from_start; // Exact pointer to macro/#include call site
    int expanded_from_length;        // Length of macro identifier or #include token
    int expanded_from_line;
} Span;


typedef struct {
    TokenType type;
    const char *start;
    int length;
    Span span;
    bool at_bol;
    bool has_space;
} Token;

typedef struct {
    const char *file;
    const char *start;
    const char *current;
    int line;
    bool at_bol;
    bool has_space;
} Lexer;

// Prepares the text of a file, in place. A line that ends in `\` continues on the next one
// (C11 5.1.1.2), even inside a token: such a line end is moved to just after its token, so
// that the token is in one piece and the lines still count right.
void lexer_join_lines(char *source);
void lexer_init(Lexer *lexer, const char *file, const char *source);
bool lexer_skip_whitespace(Lexer *lexer);
Token lexer_next_token(Lexer *lexer);

#endif // COMPILER_LEXER_H
