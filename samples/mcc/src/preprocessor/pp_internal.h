/*
 * MCC - Micro C Compiler
 * Preprocessor Internal Header
 * 
 * This file contains internal structures, constants, and function
 * declarations used by the preprocessor implementation.
 */

#ifndef MCC_PP_INTERNAL_H
#define MCC_PP_INTERNAL_H

#include "mcc.h"
#include <time.h>

/* ============================================================
 * Constants
 * ============================================================ */

#define PP_MACRO_TABLE_SIZE 1024
#define PP_MAX_MACRO_ARGS   127
#define PP_MAX_EXPAND_DEPTH 256

/* ============================================================
 * Internal Function Declarations
 * ============================================================ */

/* Hash function for macro names */
unsigned pp_hash_string(const char *s);

/* ---- Macro Management (pp_macro.c) ---- */

/* Lookup a macro by name */
mcc_macro_t *pp_lookup_macro(mcc_preprocessor_t *pp, const char *name);

/* Process #define directive */
void pp_process_define(mcc_preprocessor_t *pp);

/* Stringify a token list (for # operator) */
mcc_token_t *pp_stringify_tokens(mcc_preprocessor_t *pp, mcc_token_t *tokens);
/* The first token of `text`, lexed again by the paste and stringizing
 * operators as if it stood at `at` (no next token; NULL when out of
 * memory); `*single`: it is the text's only token and has no error.
 * `quiet`: no diagnostic, else each one at `at`. */
mcc_token_t *pp_lex_one_token(mcc_preprocessor_t *pp, const char *text, mcc_location_t at, bool quiet, bool *single);

/* Append `tok` to a singly-linked token list tracked by {head, tail}. */
static inline void pp_token_list_append(mcc_token_t **head, mcc_token_t **tail,
                                        mcc_token_t *tok)
{
    if (!tok) return;
    tok->next = NULL;
    if (!*head) *head = tok;
    if (*tail) (*tail)->next = tok;
    *tail = tok;
}

/* ---- New Expansion API (pp_expand.c) ---- */

/* Expand macros in a token list and return the result */
mcc_token_t *pp_expand_tokens(mcc_preprocessor_t *pp, mcc_token_t *tokens);

/* Process and expand a token list, emitting to output */
void pp_expand_and_emit(mcc_preprocessor_t *pp, mcc_token_t *tokens);

/* ---- Token Output (pp_token.c or preprocessor.c) ---- */

/* Emit a token to output */
void pp_emit_token(mcc_preprocessor_t *pp, mcc_token_t *tok);
/* Whether white space precedes `tok`, a line break counting as a space: what
 * replaces it is separated so (-E would otherwise glue "int\nFOO"). */
static inline bool pp_space_before(const mcc_token_t *tok)
{
    return tok->has_space || tok->at_bol;
}
/* __FILE__ or __LINE__ as `tok` names, standing at `at`: its string or
 * integer token (NULL for any other token). */
mcc_token_t *pp_predefined_token(mcc_preprocessor_t *pp, const mcc_token_t *tok, mcc_location_t at);

/* Process a single token (with macro expansion) */
void pp_process_token(mcc_preprocessor_t *pp, mcc_token_t *tok);


/* ---- Expression Evaluation (pp_expr.c) ---- */

/* Evaluate preprocessor constant expression */
int64_t pp_eval_expr(mcc_preprocessor_t *pp);

/* ---- Conditional Compilation (pp_directive.c) ---- */

/* Push/pop conditional stack */
void pp_push_cond(mcc_preprocessor_t *pp, bool condition, mcc_location_t loc);
void pp_pop_cond(mcc_preprocessor_t *pp);

/* Update skip mode based on conditional stack */
void pp_update_skip_mode(mcc_preprocessor_t *pp);

/* ---- Include Processing (pp_include.c) ---- */

/* Process #include directive */
void pp_process_include(mcc_preprocessor_t *pp);

/* Register the current file as #pragma once */
void pp_mark_pragma_once(mcc_preprocessor_t *pp);

/* Locate an include file on the search path. Returns FILE* (open) and
 * writes the resolved path into path_out. Exposed so __has_include can
 * probe without fully including the file. */
FILE *pp_find_include_file(mcc_preprocessor_t *pp, const char *filename,
                           bool is_system, char *path_out, size_t path_sz);

/* Save current lexer state to include stack */
bool pp_push_include(mcc_preprocessor_t *pp);

/* Restore lexer state from include stack */
bool pp_pop_include(mcc_preprocessor_t *pp);

/* ---- Directive Processing (pp_directive.c) ---- */

/* Process a preprocessor directive */
void pp_process_directive(mcc_preprocessor_t *pp);

/* Skip to end of line */
void pp_skip_line(mcc_preprocessor_t *pp);
/* The directive's tokens (copies) to the end of its line, which stays. */
mcc_token_t *pp_read_line(mcc_preprocessor_t *pp);

/* ---- Builtin Macros ---- */

/* Define standard predefined macros based on C standard */
void pp_define_standard_macros(mcc_preprocessor_t *pp);

/* ============================================================
 * C Standard Feature Checks for Preprocessor
 * ============================================================ */

/* Check if a preprocessor feature is enabled */
static inline bool pp_has_feature(mcc_preprocessor_t *pp, mcc_feature_id_t feat)
{
    return mcc_ctx_has_feature(pp->ctx, feat);
}

/* Common feature checks */
static inline bool pp_has_variadic_macros(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_VARIADIC);
}

static inline bool pp_has_line_comments(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_LINE_COMMENT);
}

static inline bool pp_has_pragma_operator(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_PRAGMA_OP);
}

static inline bool pp_has_empty_args(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_EMPTY_ARGS);
}

static inline bool pp_has_va_opt(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_VA_OPT);
}

static inline bool pp_has_elifdef(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_ELIFDEF);
}

static inline bool pp_has_stringify(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_STRINGIFY);
}

static inline bool pp_has_concat(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_CONCAT);
}

static inline bool pp_has_warning_directive(mcc_preprocessor_t *pp)
{
    return pp_has_feature(pp, MCC_FEAT_PP_WARNING);
}

#endif /* MCC_PP_INTERNAL_H */
