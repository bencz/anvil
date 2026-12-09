/* The lexer: tokens of the program text (source.c), with COPY and REPLACE
 * applied.
 *
 * COPY name [OF|IN library] [SUPPRESS [PRINTING]] [REPLACING a BY b ...].
 * includes a copybook, its own text replacements applied to its tokens
 * only; REPLACE a BY b ... . applies replacements to every token after it
 * (copybooks included) until REPLACE OFF or the next REPLACE.  An operand
 * is pseudo-text (==...==), a word, a literal or an identifier (a OF b,
 * its tokens in sequence); LEADING and TRAILING replace part of a word.
 * Text replaced is not scanned again by the same replacement list. */
#include "cobcy.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { COPY_DEPTH_MAX = 32 };

typedef enum match_mode {
    MATCH_WHOLE,
    MATCH_LEADING,
    MATCH_TRAILING
} match_mode;

typedef struct replacement {
    vec pattern;
    vec by;
    match_mode mode;
} replacement;

typedef struct tokens {
    token *items;
    size_t count;
    size_t capacity;
    size_t start;
} tokens;

typedef struct frame {
    source_text src;
    size_t pos;
    int picture_state;
    vec replacing;
    tokens lookahead;
    struct frame *parent;
} frame;

struct lexer {
    frame *top;
    int depth;
    bool decimal_comma;
    /* Debugging lines are compiled (WITH DEBUGGING MODE, -fdebugging-line):
     * else their tokens, COPY and REPLACE included, are left out. */
    bool debugging;
    /* scan_token met a character no token starts with (and passed it). */
    bool unexpected;
    tokens ready;
    tokens replace_ahead;
    tokens out;
    /* The stack of active REPLACE sets (vec * of replacement pairs, ISO 2002: REPLACE ALSO pushes a set, REPLACE
     * LAST OFF pops one), and their pairs as one list, the newest set's first: a text matches the newest set first. */
    vec replace_sets;
    vec replace;
};

static void tokens_push(tokens *t, token tok)
{
    if (t->start > 0 && t->start == t->count) {
        t->start = 0;
        t->count = 0;
    }
    if (t->count == t->capacity) {
        t->capacity = t->capacity ? t->capacity * 2 : 16;
        t->items = xrealloc(t->items, t->capacity * sizeof *t->items);
    }
    t->items[t->count++] = tok;
}

static size_t tokens_size(const tokens *t)
{
    return t->count - t->start;
}

static token tokens_pop(tokens *t)
{
    return t->items[t->start++];
}

static token make(token_kind kind, const char *text, size_t length, location loc, bool debug)
{
    token t = { kind, xstrndup(text, length), length, loc, debug, false };
    return t;
}

static bool word_char(int c)
{
    return isalnum(c) || c == '-' || c == '_';
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = tolower(c);
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

static bool is_separator(const source_text *src, size_t pos, bool decimal_comma)
{
    char c = src->text[pos];
    if (c == ' ' || c == '\n')
        return true;
    if (c == ';')
        return true;
    if (c == ',')
        return !(decimal_comma && pos > 0 && isdigit((unsigned char)src->text[pos - 1]) && pos + 1 < src->length &&
                 isdigit((unsigned char)src->text[pos + 1]));
    return false;
}

/* A tag ":name:" (a copybook's text to replace, part of a word). */
static size_t colon_tag_end(const source_text *src, size_t pos)
{
    size_t end = pos + 1;
    while (end < src->length && word_char((unsigned char)src->text[end]))
        end++;
    return end + 1;
}

static bool colon_tag_at(const source_text *src, size_t pos)
{
    if (pos >= src->length || src->text[pos] != ':' || pos + 1 >= src->length || !isalpha((unsigned char)src->text[pos + 1]))
        return false;
    size_t end = pos + 1;
    while (end < src->length && word_char((unsigned char)src->text[end]))
        end++;
    return end < src->length && src->text[end] == ':';
}

static token string_literal(frame *f, location loc, bool debug, int prefix)
{
    source_text *src = &f->src;
    char quote = src->text[f->pos++];
    size_t capacity = 64;
    size_t length = 0;
    char *bytes = xmalloc(capacity);
    bool closed = false;
    while (f->pos < src->length && src->text[f->pos] != '\n') {
        char c = src->text[f->pos++];
        if (c == quote) {
            if (f->pos < src->length && src->text[f->pos] == quote) {
                f->pos++;
            } else {
                closed = true;
                break;
            }
        }
        if (length + 2 >= capacity) {
            capacity *= 2;
            bytes = xrealloc(bytes, capacity);
        }
        bytes[length++] = c;
    }
    if (!closed) {
        error_at(loc, "alphanumeric literal not closed");
    }
    if (prefix == 'x') {
        size_t out = 0;
        for (size_t i = 0; i + 1 < length; i += 2) {
            int high = hex_value((unsigned char)bytes[i]);
            int low = hex_value((unsigned char)bytes[i + 1]);
            if (high < 0 || low < 0) {
                error_at(loc, "invalid hexadecimal literal");
                break;
            }
            bytes[out++] = (char)(high * 16 + low);
        }
        if (length % 2) {
            error_at(loc, "a hexadecimal literal has an even number of digits");
        }
        length = out;
    } else if (prefix == 'z')
        bytes[length++] = '\0';
    bytes[length] = '\0';
    token t = { TOK_STRING, bytes, length, loc, debug, false };
    return t;
}

static token scan_token(lexer *lex, frame *f)
{
    source_text *src = &f->src;
    while (f->pos < src->length && is_separator(src, f->pos, lex->decimal_comma))
        f->pos++;
    if (f->pos >= src->length) {
        location loc = { src->file, src->length ? src->lines[src->length - 1] : 1 };
        return make(TOK_EOF, "", 0, loc, false);
    }
    size_t start = f->pos;
    location loc = { src->file, src->lines[start] };
    bool debug = src->debug[start];
    const char *text = src->text;
    char c = text[start];

    if (f->picture_state && c == '=' && start + 1 < src->length && text[start + 1] == '=')
        f->picture_state = 0;
    if (f->picture_state) {
        /* The string ends at a separator, or where pseudo-text closes ("PIC X(5)==" in a REPLACING operand). */
        size_t end = start;
        while (end < src->length && text[end] != ' ' && text[end] != '\n' && !(text[end] == '=' && end + 1 < src->length && text[end + 1] == '='))
            end++;
        size_t length = end - start;
        bool is_word = length == 2 && tolower((unsigned char)text[start]) == 'i' && tolower((unsigned char)text[start + 1]) == 's';
        if (is_word && f->picture_state == 1) {
            f->picture_state = 2;
            f->pos = end;
            return make(TOK_WORD, "is", 2, loc, debug);
        }
        /* A period, comma or semicolon ending the string is the separator. */
        if (length > 0 && (text[start + length - 1] == '.' || text[start + length - 1] == ',' || text[start + length - 1] == ';'))
            length--;
        f->pos = start + length;
        f->picture_state = 0;
        char *picture = xstrndup(text + start, length);
        for (char *p = picture; *p; p++)
            *p = (char)tolower((unsigned char)*p);
        token t = { TOK_PICTURE, picture, length, loc, debug, false };
        return t;
    }

    if (c == '"' || c == '\'')
        return string_literal(f, loc, debug, 0);
    if ((c == 'x' || c == 'X' || c == 'z' || c == 'Z' || c == 'n' || c == 'N') && start + 1 < src->length &&
        (text[start + 1] == '"' || text[start + 1] == '\'')) {
        f->pos++;
        return string_literal(f, loc, debug, tolower((unsigned char)c));
    }

    char point = lex->decimal_comma ? ',' : '.';
    bool sign = (c == '+' || c == '-') && start + 1 < src->length &&
                (isdigit((unsigned char)text[start + 1]) || (text[start + 1] == point && start + 2 < src->length && isdigit((unsigned char)text[start + 2])));
    if (sign && start > 0 && (word_char((unsigned char)text[start - 1]) || text[start - 1] == ')'))
        sign = false;
    if (isdigit((unsigned char)c) || sign || (c == point && start + 1 < src->length && isdigit((unsigned char)text[start + 1]))) {
        size_t end = start + (sign ? 1 : 0);
        while (end < src->length && isdigit((unsigned char)text[end]))
            end++;
        if (end + 1 < src->length && text[end] == point && isdigit((unsigned char)text[end + 1])) {
            end++;
            while (end < src->length && isdigit((unsigned char)text[end]))
                end++;
        }
        bool word = !sign && end < src->length && (isalpha((unsigned char)text[end]) || text[end] == '-' || text[end] == '_');
        if (!word) {
            f->pos = end;
            token t = make(TOK_NUMBER, text + start, end - start, loc, debug);
            if (lex->decimal_comma)
                for (char *p = t.text; *p; p++)
                    if (*p == ',')
                        *p = '.';
            return t;
        }
    }

    if (isalnum((unsigned char)c) || c == '_' || colon_tag_at(src, start)) {
        size_t end = start;
        for (;;) {
            while (end < src->length && word_char((unsigned char)text[end]))
                end++;
            if (!colon_tag_at(src, end))
                break;
            end = colon_tag_end(src, end);
        }
        f->pos = end;
        token t = make(TOK_WORD, text + start, end - start, loc, debug);
        for (char *p = t.text; *p; p++)
            *p = (char)tolower((unsigned char)*p);
        if (strcmp(t.text, "pic") == 0 || strcmp(t.text, "picture") == 0)
            f->picture_state = 1;
        return t;
    }

    f->pos = start + 1;
    char next = start + 1 < src->length ? text[start + 1] : '\0';
    switch (c) {
    case '.':
        return make(TOK_PERIOD, ".", 1, loc, debug);
    case '(':
        return make(TOK_LPAREN, "(", 1, loc, debug);
    case ')':
        return make(TOK_RPAREN, ")", 1, loc, debug);
    case '+':
        return make(TOK_PLUS, "+", 1, loc, debug);
    case '-':
        return make(TOK_MINUS, "-", 1, loc, debug);
    case '*':
        if (next == '*') {
            f->pos++;
            return make(TOK_POWER, "**", 2, loc, debug);
        }
        return make(TOK_STAR, "*", 1, loc, debug);
    case '/':
        return make(TOK_SLASH, "/", 1, loc, debug);
    case ':':
        return make(TOK_COLON, ":", 1, loc, debug);
    case '&':
        return make(TOK_AMPERSAND, "&", 1, loc, debug);
    case '=':
        if (next == '=') {
            f->pos++;
            return make(TOK_PSEUDO, "==", 2, loc, debug);
        }
        return make(TOK_EQUAL, "=", 1, loc, debug);
    case '<':
        if (next == '=') {
            f->pos++;
            return make(TOK_LESS_EQUAL, "<=", 2, loc, debug);
        }
        if (next == '>') {
            f->pos++;
            return make(TOK_NOT_EQUAL, "<>", 2, loc, debug);
        }
        return make(TOK_LESS, "<", 1, loc, debug);
    case '>':
        if (next == '=') {
            f->pos++;
            return make(TOK_GREATER_EQUAL, ">=", 2, loc, debug);
        }
        return make(TOK_GREATER, ">", 1, loc, debug);
    default:
        break;
    }
    error_at(loc, "unexpected character '%c'", c);
    lex->unexpected = true;
    return make(TOK_EOF, "", 0, loc, debug);
}

/* The next token, after the characters no token starts with (each reported). */
static token raw_token(lexer *lex, frame *f)
{
    for (;;) {
        token t = scan_token(lex, f);
        if (!lex->unexpected)
            return t;
        lex->unexpected = false;
        free(t.text);
    }
}

static token raw_next(lexer *lex, frame *f)
{
    bool comma = false;
    source_text *src = &f->src;
    while (f->pos < src->length && is_separator(src, f->pos, lex->decimal_comma)) {
        comma |= src->text[f->pos] == ',' || src->text[f->pos] == ';';
        f->pos++;
    }
    token t = raw_token(lex, f);
    t.after_comma = comma;
    return t;
}

static frame *open_frame(const char *path, frame *parent)
{
    frame *f = xcalloc(1, sizeof *f);
    if (!source_read(path, cobcy_options.format, &f->src)) {
        free(f);
        return NULL;
    }
    f->parent = parent;
    return f;
}

static token frame_raw(lexer *lex, frame *f)
{
    if (tokens_size(&f->lookahead))
        return tokens_pop(&f->lookahead);
    return raw_next(lex, f);
}

static token frame_peek(lexer *lex, frame *f, size_t index)
{
    while (tokens_size(&f->lookahead) <= index)
        tokens_push(&f->lookahead, raw_next(lex, f));
    return f->lookahead.items[f->lookahead.start + index];
}

static bool same_token(const token *a, const token *b)
{
    return a->kind == b->kind && a->length == b->length && memcmp(a->text, b->text, a->length) == 0;
}

static bool is_word(const token *t, const char *word)
{
    return t->kind == TOK_WORD && strcmp(t->text, word) == 0;
}

/* A replacement operand: pseudo-text, or a literal or word (an identifier:
 * words joined by OF/IN, with a parenthesized subscript list). */
typedef token (*token_source)(lexer *lex, frame *f);
typedef token (*token_peek)(lexer *lex, frame *f, size_t index);

static void push_copy(vec *out, token t)
{
    token *copy = xmalloc(sizeof *copy);
    *copy = t;
    vec_push(out, copy);
}

static bool read_operand(lexer *lex, frame *f, token_source next, token_peek peek, vec *out, location *loc)
{
    token t = next(lex, f);
    *loc = t.loc;
    if (t.kind == TOK_PSEUDO) {
        for (;;) {
            token inner = next(lex, f);
            if (inner.kind == TOK_PSEUDO)
                return true;
            if (inner.kind == TOK_EOF) {
                error_at(t.loc, "pseudo-text not closed");
                return false;
            }
            token *copy = xmalloc(sizeof *copy);
            *copy = inner;
            vec_push(out, copy);
        }
    }
    if (t.kind != TOK_WORD && t.kind != TOK_STRING && t.kind != TOK_NUMBER) {
        error_at(t.loc, "a replacing operand is pseudo-text, a word or a literal");
        return false;
    }
    push_copy(out, t);
    if (t.kind != TOK_WORD)
        return true;
    /* An identifier: qualifiers, then subscripts or reference modification. */
    for (;;) {
        token q = peek(lex, f, 0);
        token name = peek(lex, f, 1);
        if (!(is_word(&q, "of") || is_word(&q, "in")) || name.kind != TOK_WORD)
            break;
        push_copy(out, next(lex, f));
        push_copy(out, next(lex, f));
    }
    if (peek(lex, f, 0).kind == TOK_LPAREN) {
        int depth = 0;
        do {
            token inner = next(lex, f);
            if (inner.kind == TOK_EOF)
                return false;
            depth += inner.kind == TOK_LPAREN;
            depth -= inner.kind == TOK_RPAREN;
            push_copy(out, inner);
        } while (depth > 0);
    }
    return true;
}

static bool read_replacements(lexer *lex, frame *f, token_source next, token_peek peek, vec *list)
{
    for (;;) {
        token t = peek(lex, f, 0);
        if (t.kind == TOK_PERIOD) {
            next(lex, f);
            return true;
        }
        if (t.kind == TOK_EOF) {
            error_at(t.loc, "'.' expected after the replacements");
            return false;
        }
        replacement *r = xcalloc(1, sizeof *r);
        if (is_word(&t, "leading") || is_word(&t, "trailing")) {
            r->mode = is_word(&t, "leading") ? MATCH_LEADING : MATCH_TRAILING;
            next(lex, f);
        }
        location loc;
        if (!read_operand(lex, f, next, peek, &r->pattern, &loc))
            return false;
        token by = next(lex, f);
        if (!is_word(&by, "by")) {
            error_at(by.loc, "BY expected in a replacement");
            return false;
        }
        if (!read_operand(lex, f, next, peek, &r->by, &loc))
            return false;
        if (r->pattern.count == 0) {
            error_at(loc, "the text to replace is empty");
            return false;
        }
        if (r->mode != MATCH_WHOLE && (r->pattern.count != 1 || ((token *)VEC_AT(r->pattern, 0))->kind != TOK_WORD ||
                                       r->by.count > 1 || (r->by.count == 1 && ((token *)VEC_AT(r->by, 0))->kind != TOK_WORD))) {
            error_at(loc, "LEADING and TRAILING replace part of one word by part of a word");
            return false;
        }
        vec_push(list, r);
    }
}

static void process_copy(lexer *lex, frame *f, location loc)
{
    token name = frame_raw(lex, f);
    if (name.kind != TOK_WORD && name.kind != TOK_STRING) {
        error_at(name.loc, "COPY needs a text name");
        return;
    }
    char *library = NULL;
    token t = frame_peek(lex, f, 0);
    if (is_word(&t, "of") || is_word(&t, "in")) {
        frame_raw(lex, f);
        token lib = frame_raw(lex, f);
        library = lib.text;
        t = frame_peek(lex, f, 0);
    }
    if (is_word(&t, "suppress")) {
        frame_raw(lex, f);
        t = frame_peek(lex, f, 0);
        if (is_word(&t, "printing")) {
            frame_raw(lex, f);
            t = frame_peek(lex, f, 0);
        }
    }
    vec replacing = { 0 };
    if (is_word(&t, "replacing")) {
        frame_raw(lex, f);
        if (!read_replacements(lex, f, frame_raw, frame_peek, &replacing))
            return;
    } else {
        token period = frame_raw(lex, f);
        if (period.kind != TOK_PERIOD) {
            error_at(period.loc, "'.' expected after COPY %s", name.text);
            return;
        }
    }
    char *path = source_find_copybook(name.text, library, f->src.file);
    if (!path) {
        error_at(loc, "copybook '%s' not found", name.text);
        return;
    }
    if (lex->depth >= COPY_DEPTH_MAX) {
        error_at(loc, "COPY nested too deeply (a copybook that copies itself?)");
        return;
    }
    frame *child = open_frame(path, f);
    if (!child) {
        error_at(loc, "cannot read copybook '%s'", path);
        return;
    }
    child->replacing = replacing;
    lex->top = child;
    lex->depth++;
}

/* Tries the replacements at the next tokens (peek gives them); on a match,
 * pushes the replacement to `out`, consumes the matched tokens with
 * `take` and returns true. */
static bool apply_replacement(lexer *lex, frame *f, vec *list, token (*peek)(lexer *, frame *, size_t), token (*take)(lexer *, frame *),
                              tokens *out)
{
    for (size_t r = 0; r < list->count; r++) {
        replacement *rep = VEC_AT(*list, r);
        const token *only = rep->pattern.count == 1 ? VEC_AT(rep->pattern, 0) : NULL;
        if (rep->mode == MATCH_WHOLE && only && only->kind == TOK_WORD && only->text[0] == ':' && rep->by.count <= 1) {
            /* A ":tag:" is replaced wherever it stands in a word. */
            token t = peek(lex, f, 0);
            char *at = t.kind == TOK_WORD ? strstr(t.text, only->text) : NULL;
            if (!at)
                continue;
            take(lex, f);
            const char *by = rep->by.count ? ((token *)VEC_AT(rep->by, 0))->text : "";
            char *word = xprintf("%.*s%s%s", (int)(at - t.text), t.text, by, at + only->length);
            token replaced = { TOK_WORD, word, strlen(word), t.loc, t.debug, false };
            tokens_push(out, replaced);
            return true;
        }
        if (rep->mode != MATCH_WHOLE) {
            token t = peek(lex, f, 0);
            const token *pattern = VEC_AT(rep->pattern, 0);
            if (t.kind != TOK_WORD || t.length < pattern->length)
                continue;
            size_t at = rep->mode == MATCH_LEADING ? 0 : t.length - pattern->length;
            if (memcmp(t.text + at, pattern->text, pattern->length) != 0)
                continue;
            take(lex, f);
            const char *by = rep->by.count ? ((token *)VEC_AT(rep->by, 0))->text : "";
            char *word = rep->mode == MATCH_LEADING ? xprintf("%s%s", by, t.text + pattern->length)
                                                    : xprintf("%.*s%s", (int)(t.length - pattern->length), t.text, by);
            if (*word) {
                token replaced = { TOK_WORD, word, strlen(word), t.loc, t.debug, false };
                tokens_push(out, replaced);
            }
            return true;
        }
        size_t i = 0;
        for (; i < rep->pattern.count; i++) {
            token t = peek(lex, f, i);
            if (!same_token(&t, VEC_AT(rep->pattern, i)))
                break;
        }
        if (i < rep->pattern.count)
            continue;
        token first = peek(lex, f, 0);
        for (i = 0; i < rep->pattern.count; i++)
            take(lex, f);
        for (size_t j = 0; j < rep->by.count; j++) {
            token t = *(token *)VEC_AT(rep->by, j);
            t.loc = first.loc;
            tokens_push(out, t);
        }
        return true;
    }
    return false;
}

/* The next token after COPY and the copybooks' REPLACING. */
static token next_copied(lexer *lex)
{
    for (;;) {
        if (tokens_size(&lex->ready))
            return tokens_pop(&lex->ready);
        frame *f = lex->top;
        token t = frame_peek(lex, f, 0);
        if (t.kind == TOK_EOF) {
            if (!f->parent)
                return frame_raw(lex, f);
            lex->top = f->parent;
            lex->depth--;
            continue;
        }
        if (is_word(&t, "copy") && (!t.debug || lex->debugging)) {
            frame_raw(lex, f);
            process_copy(lex, f, t.loc);
            continue;
        }
        if (f->replacing.count && apply_replacement(lex, f, &f->replacing, frame_peek, frame_raw, &lex->ready))
            continue;
        return frame_raw(lex, f);
    }
}

static token replace_peek(lexer *lex, frame *f, size_t index)
{
    (void)f;
    while (tokens_size(&lex->replace_ahead) <= index)
        tokens_push(&lex->replace_ahead, next_copied(lex));
    return lex->replace_ahead.items[lex->replace_ahead.start + index];
}

static token replace_take(lexer *lex, frame *f)
{
    (void)f;
    if (tokens_size(&lex->replace_ahead))
        return tokens_pop(&lex->replace_ahead);
    return next_copied(lex);
}

lexer *lexer_open(const char *path)
{
    frame *root = open_frame(path, NULL);
    if (!root)
        return NULL;
    lexer *lex = xcalloc(1, sizeof *lex);
    lex->top = root;
    return lex;
}

static void active_replacements(lexer *lex)
{
    lex->replace.count = 0;
    for (size_t i = lex->replace_sets.count; i-- > 0;) {
        vec *set = VEC_AT(lex->replace_sets, i);
        for (size_t k = 0; k < set->count; k++)
            vec_push(&lex->replace, VEC_AT(*set, k));
    }
}

/* Ends the newest `count` REPLACE sets (all of them for REPLACE OFF and before a REPLACE without ALSO). */
static void pop_replace_sets(lexer *lex, size_t count)
{
    while (count-- > 0 && lex->replace_sets.count) {
        vec *set = VEC_AT(lex->replace_sets, --lex->replace_sets.count);
        free(set->items);
        free(set);
    }
    active_replacements(lex);
}

token lexer_next(lexer *lex)
{
    for (;;) {
        if (tokens_size(&lex->out))
            return tokens_pop(&lex->out);
        token t = replace_peek(lex, NULL, 0);
        if (is_word(&t, "replace") && (!t.debug || lex->debugging)) {
            replace_take(lex, NULL);
            token next = replace_peek(lex, NULL, 0);
            bool also = is_word(&next, "also");
            bool last = is_word(&next, "last");
            if (also || last) {
                replace_take(lex, NULL);
                next = replace_peek(lex, NULL, 0);
            }
            if (is_word(&next, "off")) {
                replace_take(lex, NULL);
                token period = replace_take(lex, NULL);
                if (period.kind != TOK_PERIOD)
                    error_at(period.loc, "'.' expected after REPLACE OFF");
                if (also)
                    error_at(next.loc, "REPLACE ALSO takes replacements, not OFF");
                pop_replace_sets(lex, last ? 1 : lex->replace_sets.count);
                continue;
            }
            if (last)
                error_at(next.loc, "REPLACE LAST is followed by OFF");
            vec *set = xcalloc(1, sizeof *set);
            read_replacements(lex, NULL, replace_take, replace_peek, set);
            if (!also)
                pop_replace_sets(lex, lex->replace_sets.count);
            vec_push(&lex->replace_sets, set);
            active_replacements(lex);
            continue;
        }
        if (lex->replace.count && apply_replacement(lex, NULL, &lex->replace, replace_peek, replace_take, &lex->out))
            continue;
        return replace_take(lex, NULL);
    }
}

/* The length of the word at `text` (letters, digits, hyphens). */
static size_t word_length(const char *text, size_t length)
{
    size_t word = 0;
    while (word < length && (isalnum((unsigned char)text[word]) || text[word] == '-'))
        word++;
    return word;
}

static bool word_is(const char *text, size_t word, const char *expected)
{
    return strlen(expected) == word && strncasecmp(text, expected, word) == 0;
}

/* The word of letters, digits and hyphens at text[*at] (after separators), its bounds in *start and *end. */
static bool next_source_word(const char *text, size_t length, size_t *at, size_t *start, size_t *end)
{
    while (*at < length && (text[*at] == ' ' || text[*at] == '\n' || text[*at] == '"' || text[*at] == '\''))
        (*at)++;
    *start = *at;
    while (*at < length && (isalnum((unsigned char)text[*at]) || text[*at] == '-'))
        (*at)++;
    *end = *at;
    return *end > *start;
}

bool lexer_has_end_program(const lexer *lex, const char *name)
{
    const frame *root = lex->top;
    while (root->parent)
        root = root->parent;
    const char *text = root->src.text;
    size_t length = root->src.length;
    size_t name_length = strlen(name);
    for (size_t i = 0; i < length; i++) {
        if (i > 0 && (isalnum((unsigned char)text[i - 1]) || text[i - 1] == '-'))
            continue;
        size_t at = i;
        size_t start;
        size_t end;
        if (!next_source_word(text, length, &at, &start, &end) || start != i || !word_is(text + start, end - start, "end"))
            continue;
        if (!next_source_word(text, length, &at, &start, &end) || !word_is(text + start, end - start, "program"))
            continue;
        if (next_source_word(text, length, &at, &start, &end) && end - start == name_length && strncasecmp(text + start, name, name_length) == 0)
            return true;
    }
    return false;
}

/* Whether the line at `text` starts what ends a comment entry: a paragraph
 * of the IDENTIFICATION DIVISION (its name and a period), a division header
 * (its name and DIVISION) or END PROGRAM; a line of the entry that only
 * starts with one of those words goes on with it. */
bool is_comment_paragraph(const char *word, size_t length)
{
    static const char *const paragraphs[] = { "author", "installation", "date-written", "date-compiled", "security", "remarks" };
    for (size_t i = 0; i < sizeof paragraphs / sizeof paragraphs[0]; i++)
        if (word_is(word, length, paragraphs[i]))
            return true;
    return false;
}

static bool starts_paragraph(const char *text, size_t length)
{
    static const char *const divisions[] = { "identification", "id", "environment", "data", "procedure" };
    size_t word = word_length(text, length);
    size_t next = word;
    while (next < length && text[next] == ' ')
        next++;
    size_t second = word_length(text + next, length - next);
    if (is_comment_paragraph(text, word))
        return next < length && text[next] == '.';
    for (size_t i = 0; i < sizeof divisions / sizeof divisions[0]; i++)
        if (word_is(text, word, divisions[i]))
            return word_is(text + next, second, "division");
    return word_is(text, word, "end") && word_is(text + next, second, "program");
}

void lexer_skip_comment_entry(lexer *lex)
{
    frame *f = lex->top;
    source_text *src = &f->src;
    f->lookahead.start = f->lookahead.count = 0;
    while (f->pos < src->length) {
        while (f->pos < src->length && src->text[f->pos] != '\n')
            f->pos++;
        size_t start = f->pos + 1;
        while (start < src->length && src->text[start] == ' ')
            start++;
        if (start >= src->length || starts_paragraph(src->text + start, src->length - start))
            return;
        f->pos = start;
    }
}

void lexer_set_decimal_comma(lexer *lex, bool on)
{
    lex->decimal_comma = on;
}

void lexer_set_debugging(lexer *lex, bool on)
{
    lex->debugging = on;
}

bool lexer_debugging(const lexer *lex)
{
    return lex->debugging;
}

