#include "pp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pp_init(Preprocessor *pp, Arena *arena, StringInterner *interner,
             DiagEngine *diag, const char *filename, const char *source) {
    pp->arena = arena;
    pp->interner = interner;
    pp->diag = diag;

    const char *last_slash = strrchr(filename, '/');
    if (last_slash) {
        size_t dir_len = (size_t)(last_slash - filename + 1);
        pp->base_dir = intern_slice(interner, filename, dir_len);
    } else {
        pp->base_dir = "";
    }

    pp->stack_top = 0;
    pp->cond_top = -1;
    pp->cond_stack = NULL;
    pp->cond_cap = 0;
    pp->macro_count = 0;
    pp->macro_capacity = 64;
    pp->macros = ARENA_ARRAY(arena, Macro, (size_t)pp->macro_capacity);

    InternedStr interned_file = intern_cstr(interner, filename);
    if (diag) {
        diag_register_source(diag, interned_file, source);
    }

    InputSource *src = &pp->stack[0];
    memset(src, 0, sizeof(InputSource));
    src->kind = SRC_FILE;
    lexer_init(&src->lexer, interned_file, source);
}

static Macro *pp_alloc_macro(Preprocessor *pp) {
    if (pp->macro_count >= pp->macro_capacity) {
        int new_cap = pp->macro_capacity * 2;
        Macro *new_macros = ARENA_ARRAY(pp->arena, Macro, (size_t)new_cap);
        memcpy(new_macros, pp->macros, sizeof(Macro) * (size_t)pp->macro_count);
        pp->macros = new_macros;
        pp->macro_capacity = new_cap;
    }
    Macro *m = &pp->macros[pp->macro_count++];
    memset(m, 0, sizeof(Macro));
    return m;
}

static Macro *pp_find_macro(Preprocessor *pp, InternedStr name) {
    for (int i = 0; i < pp->macro_count; i++) {
        if (pp->macros[i].name == name) {
            return &pp->macros[i];
        }
    }
    return NULL;
}

static char *read_file_into_arena(Arena *arena, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);

    char *buf = arena_alloc_aligned(arena, (size_t)size + 1, 1);
    size_t read_bytes = fread(buf, 1, (size_t)size, f);
    buf[read_bytes] = '\0';
    fclose(f);
    return buf;
}

static Token pp_raw_next(Preprocessor *pp) {
    while (pp->stack_top >= 0) {
        InputSource *top = &pp->stack[pp->stack_top];

        if (top->kind == SRC_FILE) {
            Token t = lexer_next_token(&top->lexer);
            if (t.type == TOKEN_EOF) {
                pp->stack_top--;
                continue;
            }
            if (top->call_site.file != NULL) {
                t.span.expanded_from_file = top->call_site.file;
                t.span.expanded_from_start = top->call_site.start;
                t.span.expanded_from_length = top->call_site.length;
                t.span.expanded_from_line = top->call_site.line;
            }
            return t;
        } else {
            if (top->token_index >= top->token_count) {
                if (top->active_macro) top->active_macro->is_expanding = false;
                pp->stack_top--;
                continue;
            }
            Token t = top->tokens[top->token_index++];
            t.span.expanded_from_file = top->call_site.file;
            t.span.expanded_from_start = top->call_site.start;
            t.span.expanded_from_length = top->call_site.length;
            t.span.expanded_from_line = top->call_site.line;
            return t;
        }
    }
    return (Token){ TOKEN_EOF, "", 0, { "<eof>", NULL, 0, 0, NULL, NULL, 0, 0 }, true, false };
}

static bool pp_is_skipping(const Preprocessor *pp) {
    return pp->cond_top >= 0 && !pp->cond_stack[pp->cond_top].active;
}

static void pp_skip_to_eol(Preprocessor *pp) {
    while (pp->stack_top >= 0) {
        InputSource *top = &pp->stack[pp->stack_top];
        if (top->kind != SRC_FILE) break;
        lexer_skip_whitespace(&top->lexer);
        if (top->lexer.at_bol || *top->lexer.current == '\0') break;
        pp_raw_next(pp);
    }
}

static void pp_handle_undef(Preprocessor *pp) {
    Token name_tok = pp_raw_next(pp);
    if (name_tok.type != TOKEN_IDENTIFIER) return;
    InternedStr name = intern_slice(pp->interner, name_tok.start, (size_t)name_tok.length);
    for (int i = 0; i < pp->macro_count; i++) {
        if (pp->macros[i].name == name) {
            pp->macros[i] = pp->macros[--pp->macro_count];
            break;
        }
    }
}

static void pp_handle_define(Preprocessor *pp) {
    Token name_tok = pp_raw_next(pp);
    if (name_tok.type != TOKEN_IDENTIFIER || name_tok.at_bol) {
        fprintf(stderr, "Error: Expected macro name after #define\n");
        return;
    }

    Macro *m = pp_alloc_macro(pp);
    m->name = intern_slice(pp->interner, name_tok.start, (size_t)name_tok.length);

    Lexer *lex = &pp->stack[pp->stack_top].lexer;
    if (*lex->current == '(') {
        m->is_function_like = true;
        pp_raw_next(pp); // consume '('

        ArenaVec params = {0};
        for (;;) {
            Token param = pp_raw_next(pp);
            if (param.type == TOKEN_RPAREN) break;
            if (param.type == TOKEN_IDENTIFIER) {
                ARENA_VEC_PUSH(pp->arena, params, InternedStr) =
                    intern_slice(pp->interner, param.start, (size_t)param.length);
            }
            Token next = pp_raw_next(pp);
            if (next.type == TOKEN_RPAREN) break;
        }
        m->params = params.data;
        m->param_count = (int)params.len;
    }

    ArenaVec body = {0};
    while (pp->stack_top >= 0) {
        InputSource *top = &pp->stack[pp->stack_top];
        lexer_skip_whitespace(&top->lexer);
        if (top->lexer.at_bol || *top->lexer.current == '\0') break;

        Token body_tok = pp_raw_next(pp);
        ARENA_VEC_PUSH(pp->arena, body, Token) = body_tok;
    }
    m->body = body.data;
    m->body_count = (int)body.len;
}

static void pp_handle_include(Preprocessor *pp, Span include_span) {
    InputSource *top = &pp->stack[pp->stack_top];
    lexer_skip_whitespace(&top->lexer);

    char delimiter = *top->lexer.current;
    char closing = (delimiter == '"') ? '"' : (delimiter == '<') ? '>' : '\0';
    if (!closing) {
        fprintf(stderr, "Error: Expected \"file\" or <file> after #include\n");
        return;
    }

    top->lexer.current++;
    const char *path_start = top->lexer.current;
    while (*top->lexer.current != closing &&
           *top->lexer.current != '\n' &&
           *top->lexer.current != '\0') {
        top->lexer.current++;
    }
    size_t path_len = (size_t)(top->lexer.current - path_start);
    if (*top->lexer.current == closing) top->lexer.current++;

    InternedStr path = intern_slice(pp->interner, path_start, path_len);

    // `va_list` and `va_start`/`va_arg`/`va_end`/`va_copy` are compiler built-ins
    if (delimiter == '<' && strcmp(path, "stdarg.h") == 0) {
        return;
    }

    char full_path[512];
    char *file_content = NULL;

    if (pp->base_dir[0] != '\0' && path[0] != '/') {
        snprintf(full_path, sizeof(full_path), "%s%s", pp->base_dir, path);
        file_content = read_file_into_arena(pp->arena, full_path);
    }
    if (!file_content) {
        file_content = read_file_into_arena(pp->arena, path);
    }

    if (!file_content) {
        diag_emit(pp->diag, DIAG_ERROR, include_span,
                  "cannot find included header file", "file not found");
        return;
    }

    if (pp->diag) {
        diag_register_source(pp->diag, path, file_content);
    }

    if (pp->stack_top + 1 >= PP_MAX_INPUT_DEPTH) {
        diag_emit(pp->diag, DIAG_ERROR, include_span,
                  "`#include` nested too deeply (is a header including itself?)",
                  "include depth limit reached here");
        return;
    }

    pp->stack_top++;
    InputSource *inc = &pp->stack[pp->stack_top];
    memset(inc, 0, sizeof(InputSource));
    inc->kind = SRC_FILE;
    inc->call_site = include_span;
    lexer_init(&inc->lexer, path, file_content);
}

static bool pp_expand_macro(Preprocessor *pp, Macro *m, Token ident_tok) {
    if (m->is_expanding) return false;

    if (pp->stack_top + 1 >= PP_MAX_INPUT_DEPTH) {
        diag_emit(pp->diag, DIAG_ERROR, ident_tok.span,
                  "macro expansion nested too deeply", "expansion depth limit reached here");
        return false;
    }

    // One token list per argument, each grown as needed
    ArenaVec args = {0};   // ArenaVec of Token
    if (m->is_function_like) {
        Token lparen = pp_raw_next(pp);
        if (lparen.type != TOKEN_LPAREN) return false;

        ARENA_VEC_PUSH(pp->arena, args, ArenaVec) = (ArenaVec){0};
        int paren_depth = 0;
        for (;;) {
            Token t = pp_raw_next(pp);
            if (t.type == TOKEN_EOF) break;
            if (t.type == TOKEN_RPAREN && paren_depth == 0) break;
            if (t.type == TOKEN_COMMA && paren_depth == 0) {
                ARENA_VEC_PUSH(pp->arena, args, ArenaVec) = (ArenaVec){0};
                continue;
            }
            if (t.type == TOKEN_LPAREN) paren_depth++;
            if (t.type == TOKEN_RPAREN) paren_depth--;
            ArenaVec *cur = (ArenaVec *)args.data + (args.len - 1);
            ARENA_VEC_PUSH(pp->arena, *cur, Token) = t;
        }
    }
    const ArenaVec *arg_list = args.data;

    int total_tokens = 0;
    for (int i = 0; i < m->body_count; i++) {
        Token bt = m->body[i];
        int matched = -1;
        if (m->is_function_like && bt.type == TOKEN_IDENTIFIER) {
            InternedStr bt_name = intern_slice(pp->interner, bt.start, (size_t)bt.length);
            for (int p = 0; p < m->param_count; p++) {
                if (m->params[p] == bt_name) {
                    matched = p;
                    break;
                }
            }
        }
        if (matched >= 0) {
            total_tokens += (size_t)matched < args.len ? (int)arg_list[matched].len : 0;
        } else {
            total_tokens += 1;
        }
    }

    Token *expanded = ARENA_ARRAY(pp->arena, Token, (size_t)(total_tokens > 0 ? total_tokens : 1));
    int exp_count = 0;

    for (int i = 0; i < m->body_count; i++) {
        Token bt = m->body[i];
        int matched = -1;
        if (m->is_function_like && bt.type == TOKEN_IDENTIFIER) {
            InternedStr bt_name = intern_slice(pp->interner, bt.start, (size_t)bt.length);
            for (int p = 0; p < m->param_count; p++) {
                if (m->params[p] == bt_name) {
                    matched = p;
                    break;
                }
            }
        }

        if (matched >= 0) {
            if ((size_t)matched < args.len) {
                const Token *arg = arg_list[matched].data;
                for (size_t k = 0; k < arg_list[matched].len; k++) {
                    expanded[exp_count++] = arg[k];
                }
            }
        } else {
            expanded[exp_count++] = bt;
        }
    }

    m->is_expanding = true;
    pp->stack_top++;
    InputSource *msrc = &pp->stack[pp->stack_top];
    memset(msrc, 0, sizeof(InputSource));
    msrc->kind = SRC_MACRO;
    msrc->tokens = expanded;
    msrc->token_count = exp_count;
    msrc->active_macro = m;
    msrc->call_site = ident_tok.span;
    return true;
}

Token pp_next_token(Preprocessor *pp) {
    for (;;) {
        Token t = pp_raw_next(pp);

        if (t.type == TOKEN_HASH && t.at_bol) {
            Token directive = pp_raw_next(pp);
            if (directive.type == TOKEN_IDENTIFIER || directive.type == TOKEN_ELSE) {
                InternedStr dir = intern_slice(pp->interner, directive.start, (size_t)directive.length);

                if (strcmp(dir, "ifdef") == 0 || strcmp(dir, "ifndef") == 0) {
                    bool is_ifndef = (dir[2] == 'n');
                    Token sym = pp_raw_next(pp);
                    bool defined = false;
                    if (sym.type == TOKEN_IDENTIFIER) {
                        InternedStr sname = intern_slice(pp->interner, sym.start, (size_t)sym.length);
                        defined = (pp_find_macro(pp, sname) != NULL);
                    }
                    pp_skip_to_eol(pp);

                    bool parent_active = !pp_is_skipping(pp);
                    bool cond = is_ifndef ? !defined : defined;
                    if (pp->cond_top + 1 == pp->cond_cap) {
                        int cap = pp->cond_cap ? pp->cond_cap * 2 : 16;
                        CondFrame *grown = ARENA_ARRAY(pp->arena, CondFrame, (size_t)cap);
                        if (pp->cond_top >= 0) {
                            memcpy(grown, pp->cond_stack, sizeof(CondFrame) * (size_t)(pp->cond_top + 1));
                        }
                        pp->cond_stack = grown;
                        pp->cond_cap = cap;
                    }
                    pp->cond_top++;
                    pp->cond_stack[pp->cond_top] = (CondFrame){
                        .active = parent_active && cond,
                        .seen_true = cond,
                        .seen_else = false
                    };
                    continue;
                }

                if (strcmp(dir, "else") == 0) {
                    pp_skip_to_eol(pp);
                    if (pp->cond_top < 0 || pp->cond_stack[pp->cond_top].seen_else) {
                        diag_emit(pp->diag, DIAG_ERROR, directive.span,
                                  "unexpected `#else` directive", "unmatched `#else`");
                    } else {
                        CondFrame *f = &pp->cond_stack[pp->cond_top];
                        bool parent_active = (pp->cond_top == 0) || pp->cond_stack[pp->cond_top - 1].active;
                        f->active = parent_active && !f->seen_true;
                        f->seen_true = true;
                        f->seen_else = true;
                    }
                    continue;
                }

                if (strcmp(dir, "endif") == 0) {
                    pp_skip_to_eol(pp);
                    if (pp->cond_top < 0) {
                        diag_emit(pp->diag, DIAG_ERROR, directive.span,
                                  "unexpected `#endif` without matching `#ifdef`/`#ifndef`",
                                  "unmatched `#endif`");
                    } else {
                        pp->cond_top--;
                    }
                    continue;
                }

                // Ignore all other directives while inside a false #ifdef/#ifndef branch
                if (pp_is_skipping(pp)) {
                    pp_skip_to_eol(pp);
                    continue;
                }

                if (strcmp(dir, "define") == 0) {
                    pp_handle_define(pp);
                    continue;
                }
                if (strcmp(dir, "undef") == 0) {
                    pp_handle_undef(pp);
                    continue;
                }
                if (strcmp(dir, "include") == 0) {
                    pp_handle_include(pp, t.span);
                    continue;
                }
            }
            if (!pp_is_skipping(pp)) {
                diag_emit(pp->diag, DIAG_ERROR, directive.span,
                          "unknown preprocessor directive", "unsupported directive");
            }
            continue;
        }

        // Discard normal tokens inside inactive #ifdef / #ifndef branches
        if (pp_is_skipping(pp)) {
            continue;
        }

        if (t.type == TOKEN_IDENTIFIER) {
            InternedStr name = intern_slice(pp->interner, t.start, (size_t)t.length);
            Macro *m = pp_find_macro(pp, name);
            if (m && pp_expand_macro(pp, m, t)) {
                continue;
            }
        }

        return t;
    }
}
