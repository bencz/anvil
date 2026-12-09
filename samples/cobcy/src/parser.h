/* The parser's shared state and helpers (parse.c, parse_data.c,
 * parse_expr.c, parse_proc.c). */
#ifndef COBCY_PARSER_H
#define COBCY_PARSER_H

#include "cobcy.h"

enum { LOOKAHEAD_MAX = 1024 };

typedef struct parser {
    lexer *lex;
    token ahead[LOOKAHEAD_MAX];
    int ahead_count;
    token last;
    program *prog;
    /* Set while a syntax error is being recovered from: the rest of the
     * sentence (or data entry) is skipped. */
    bool recovering;
} parser;

extern parser P;

token *peek(int n);
token next_token(void);
bool at_word(const char *word);
bool at_word_n(int n, const char *word);
bool at_kind(token_kind kind);
bool accept_word(const char *word);
/* Accepts any of the NULL-terminated alternatives; returns its index or -1. */
int accept_one(const char *const *words);
bool accept_kind(token_kind kind);
bool expect_word(const char *word);
bool expect_kind(token_kind kind, const char *what);
void syntax_error(void);
void syntax_error_at(const token *t);
/* Skips to the token after the next period. */
void skip_to_period(void);
void expect_period(void);
bool is_reserved(const char *word);
bool is_verb(const char *word);
/* A user-defined word (not reserved) at the current position. */
bool at_user_word(void);
/* At "name DIVISION"; at "IDENTIFICATION DIVISION" or "ID DIVISION". */
bool at_division(const char *name);
bool at_identification(void);
/* The entry named `word` of a SPECIAL-NAMES list (CLASS, SYMBOLIC CHARACTERS, switch conditions, mnemonic names) of
 * the program or of a program containing it: `list` is the list's offset in a program (offsetof), and every entry
 * starts with its `char *name`. */
void *special_name(size_t list, const char *word);
char *expect_name(const char *what);

/* parse_expr.c */
literal parse_literal(void);
bool at_literal(void);
bool literal_from_token(const token *t, literal *out);
qualname parse_qualname(void);
/* An identifier: a qualified data name with subscripts and reference
 * modification, a literal or figurative constant, FUNCTION name(args),
 * LENGTH OF / ADDRESS OF item.  NULL after a diagnostic. */
ref *parse_ref(void);
ref *parse_item_ref(void);
ref *parse_table_ref(void);
bool at_ref(void);
expr *parse_expr(void);
cond *parse_cond(void);
/* A relational operator: [IS] [NOT] and the operator; false after a diagnostic (never where the parser saw a relation
 * ahead, at_relation_from in parse_expr.c). */
bool parse_relation(relation *out, bool *negated);
/* A token only a condition has: a relational operator, AND, OR, NOT or a class or sign word. */
bool is_condition_token(const token *t);
/* Whether an expression is a condition name alone (a level-88 item). */
bool is_condition_name(const expr *e);
/* Resolution of names in the procedure division. */
data_item *lookup_item(const qualname *name);

/* parse_data.c */
void parse_data_division(void);
/* A screen clause of a SCREEN SECTION entry, or with `statement` a phrase of
 * an extended DISPLAY or ACCEPT (AT, WITH, UPDATE, TIMEOUT; no FROM, TO or
 * USING), into `info`; false when none is at the current token. */
bool parse_screen_phrase(screen_info *info, bool statement);
screen_info *new_screen_info(void);
void parse_select(void);
void resolve_file_names(program *prog);

/* parse_proc.c */
void parse_procedure_division(void);
/* Statements until one that cannot start a statement. */
void parse_statements(vec *out);

#endif
