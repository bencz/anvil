/*
 * MCC - Micro C Compiler
 * Preprocessor - Macro Management
 * 
 * This file handles macro definition, lookup, and expansion.
 */

#include "pp_internal.h"
#include "target.h"
#include <limits.h>

/* ============================================================
 * Hash Function
 * ============================================================ */

unsigned pp_hash_string(const char *s)
{
    unsigned h = 0;
    while (*s) {
        h = h * 31 + (unsigned char)*s++;
    }
    return h;
}

/* ============================================================
 * Macro Lookup
 * ============================================================ */

mcc_macro_t *pp_lookup_macro(mcc_preprocessor_t *pp, const char *name)
{
    unsigned h = pp_hash_string(name) % pp->macro_table_size;
    for (mcc_macro_t *m = pp->macros[h]; m; m = m->next) {
        if (strcmp(m->name, name) == 0) {
            return m;
        }
    }
    return NULL;
}

/* ============================================================
 * Helper Functions
 * ============================================================ */

/* Helper to get token text, using token_type_str for punctuation */
static const char *stringify_get_token_text(mcc_token_t *t)
{
    if (t->raw_text) return t->raw_text;
    if (t->text) return t->text;
    /* For punctuation tokens, use the standard representation */
    return mcc_token_type_name(t->type);
}

/* What a token's spelling denotes in the string a # makes of it: a
 * literal's spelling, any other token's text, where a universal character
 * name is the character it names (as the string literal "\u00e1" denotes
 * U+00E1).  A redefinition compares the replacement lists by it (C11
 * 6.10.3p2: a literal's encoding prefix counts). */
static const char *stringify_get_token_value(mcc_token_t *t)
{
    bool literal = t->type == TOK_STRING_LIT || t->type == TOK_CHAR_LIT;
    return !literal && t->text ? t->text : stringify_get_token_text(t);
}

/* Stringify a token list (for # operator) */
mcc_token_t *pp_stringify_tokens(mcc_preprocessor_t *pp, mcc_token_t *tokens)
{
    /* Calculate required buffer size */
    size_t len = 2; /* For quotes */
    for (mcc_token_t *t = tokens; t; t = t->next) {
        if (t != tokens && t->has_space) len++; /* Space between tokens */
        const char *text = stringify_get_token_text(t);
        size_t value_len = strlen(stringify_get_token_value(t));
        size_t spelled_len = strlen(text);
        if (t->type == TOK_STRING_LIT || t->type == TOK_CHAR_LIT) {
            /* Need to escape quotes and backslashes in the content */
            for (const char *p = text; *p; p++) {
                if (*p == '"' || *p == '\\') spelled_len++;
            }
        }
        len += spelled_len > value_len ? spelled_len : value_len;
    }
    len++; /* Null terminator */

    /* `buf` is the literal as written (quoted, with \ before each " and \
     * of a string or character literal); `value` is what it denotes
     * (stringify_get_token_value). */
    char *buf = mcc_alloc(pp->ctx, len);
    char *value = mcc_alloc(pp->ctx, len);
    if (!buf || !value) return NULL;
    char *p = buf, *v = value;
    *p++ = '"';

    for (mcc_token_t *t = tokens; t; t = t->next) {
        if (t != tokens && t->has_space) *p++ = *v++ = ' ';
        bool literal = t->type == TOK_STRING_LIT || t->type == TOK_CHAR_LIT;
        for (const char *s = stringify_get_token_text(t); *s; s++) {
            if (literal && (*s == '"' || *s == '\\')) *p++ = '\\';
            *p++ = *s;
        }
        for (const char *s = stringify_get_token_value(t); *s; s++)
            *v++ = *s;
    }
    *p++ = '"';
    *p = '\0';
    *v = '\0';

    mcc_token_t *result = mcc_token_create(pp->ctx);
    if (!result) return NULL;
    result->type = TOK_STRING_LIT;
    result->text = value;
    result->text_len = (size_t)(v - value);
    result->raw_text = buf; /* Full string with quotes */
    result->literal.string_val.value = value;
    result->literal.string_val.length = (size_t)(v - value);
    return result;
}



/* ============================================================
 * #define Processing
 * ============================================================ */

void pp_process_define(mcc_preprocessor_t *pp)
{
    mcc_token_t *name_tok = mcc_lexer_next(pp->lexer);
    if (name_tok->type != TOK_IDENT) {
        mcc_error(pp->ctx, "Expected identifier after #define");
        pp_skip_line(pp);
        return;
    }
    
    const char *name = mcc_strdup(pp->ctx, name_tok->text);
    
    mcc_macro_t *macro = mcc_alloc(pp->ctx, sizeof(mcc_macro_t));
    if (!name || !macro) return;
    macro->name = name;
    macro->def_loc = name_tok->location;
    
    /* Check for function-like macro (no space before paren) */
    mcc_token_t *next = mcc_lexer_peek(pp->lexer);
    if (next->type == TOK_LPAREN && !next->has_space) {
        macro->is_function_like = true;
        mcc_lexer_next(pp->lexer); /* Consume ( */
        
        /* Read parameters */
        mcc_macro_param_t *param_head = NULL, *param_tail = NULL;
        
        if (mcc_lexer_peek(pp->lexer)->type != TOK_RPAREN) {
            while (1) {
                mcc_token_t *param_tok = mcc_lexer_next(pp->lexer);
                
                if (param_tok->type == TOK_ELLIPSIS) {
                    /* Variadic macro - check C standard */
                    if (!pp_has_variadic_macros(pp)) {
                        mcc_warning(pp->ctx, "Variadic macros are a C99 feature");
                    }
                    macro->is_variadic = true;
                    break;
                }
                
                if (param_tok->type != TOK_IDENT) {
                    mcc_error(pp->ctx, "Expected parameter name");
                    pp_skip_line(pp);
                    return;
                }
                
                mcc_macro_param_t *param = mcc_alloc(pp->ctx, sizeof(mcc_macro_param_t));
                if (!param) return;
                param->name = mcc_strdup(pp->ctx, param_tok->text);
                if (!param->name) return;
                
                if (!param_head) param_head = param;
                if (param_tail) param_tail->next = param;
                param_tail = param;
                macro->num_params++;
                
                if (mcc_lexer_peek(pp->lexer)->type == TOK_COMMA) {
                    mcc_lexer_next(pp->lexer);
                } else {
                    break;
                }
            }
        }
        
        macro->params = param_head;
        mcc_lexer_expect(pp->lexer, TOK_RPAREN, ")");
    }
    
    /* Read replacement list */
    mcc_token_t *body_head = NULL, *body_tail = NULL;
    mcc_token_t *tok;
    
    while ((tok = mcc_lexer_next(pp->lexer))->type != TOK_NEWLINE &&
           tok->type != TOK_EOF) {
        tok = mcc_token_copy(pp->ctx, tok);
        tok->next = NULL;
        if (!body_head) body_head = tok;
        if (body_tail) body_tail->next = tok;
        body_tail = tok;
    }
    
    macro->body = body_head;

    /* Check for redefinition. C99 §6.10.3 requires that a redefinition be
     * "identical" (same parameters, body tokens by spelling and white space
     * between them, C11 6.10.3p1 and p2) or it's a warning; an identifier
     * compares by its name, a universal character name as the character it
     * names (stringify_get_token_value).
     * Repeating an identical #define across headers is extremely common
     * (include guards etc.) so we stay quiet in that case. */
    mcc_macro_t *existing = pp_lookup_macro(pp, name);
    if (existing) {
        bool identical = (existing->is_function_like == macro->is_function_like) &&
                         (existing->is_variadic == macro->is_variadic) &&
                         (existing->num_params == macro->num_params);
        if (identical) {
            /* Compare parameter names walking the linked lists. */
            mcc_macro_param_t *pa = existing->params;
            mcc_macro_param_t *pb = macro->params;
            while (pa && pb) {
                if (!pa->name || !pb->name || strcmp(pa->name, pb->name) != 0) {
                    identical = false;
                    break;
                }
                pa = pa->next;
                pb = pb->next;
            }
            if (pa || pb) identical = false;
        }
        if (identical) {
            /* Compare body tokens spelled-out form. */
            mcc_token_t *a = existing->body;
            mcc_token_t *b = macro->body;
            while (a && b) {
                const char *ta = stringify_get_token_value(a);
                const char *tb = stringify_get_token_value(b);
                /* White space between the tokens counts too, its amount not. */
                bool spacing = a == existing->body || a->has_space == b->has_space;
                if (!ta || !tb || strcmp(ta, tb) != 0 || !spacing) {
                    identical = false;
                    break;
                }
                a = a->next;
                b = b->next;
            }
            if (a != b) identical = false; /* one ended early */
        }
        if (!identical) {
            mcc_warning_at(pp->ctx, macro->def_loc, "Macro '%s' redefined", name);
        }
    }
    
    /* Insert into hash table */
    unsigned h = pp_hash_string(name) % pp->macro_table_size;
    macro->next = pp->macros[h];
    pp->macros[h] = macro;
}

/* ============================================================
 * Public API Implementation
 * ============================================================ */

/* The replacement list `value` lexes to, its tokens located in `origin`. */
static mcc_token_t *define_body(mcc_preprocessor_t *pp, const char *value, const char *origin)
{
    if (!value)
        return NULL;
    mcc_lexer_t *lex = mcc_lexer_create(pp->ctx);
    mcc_lexer_init_string(lex, value, origin);
    mcc_token_t *head = NULL, *tail = NULL;
    mcc_token_t *tok;
    while ((tok = mcc_lexer_next(lex))->type != TOK_EOF && tok->type != TOK_NEWLINE) {
        tok = mcc_token_copy(pp->ctx, tok);
        if (!head) head = tok;
        if (tail) tail->next = tok;
        tail = tok;
    }
    return head;
}

static void define_from(mcc_preprocessor_t *pp, const char *name, const char *value, const char *origin)
{
    /* Check if already defined */
    mcc_macro_t *existing = pp_lookup_macro(pp, name);
    if (existing) {
        existing->body = define_body(pp, value, origin);
        return;
    }
    
    /* Create new macro */
    mcc_macro_t *macro = mcc_alloc(pp->ctx, sizeof(mcc_macro_t));
    if (!macro) return;
    macro->name = mcc_strdup(pp->ctx, name);
    if (!macro->name) return;
    macro->is_function_like = false;
    macro->body = define_body(pp, value, origin);
    
    /* Insert into hash table */
    unsigned h = pp_hash_string(name) % pp->macro_table_size;
    macro->next = pp->macros[h];
    pp->macros[h] = macro;
}

void mcc_preprocessor_define(mcc_preprocessor_t *pp, const char *name, const char *value)
{
    define_from(pp, name, value, "<define>");
}

/* A macro the implementation predefines: its text draws no diagnostic
 * meant for the program's (a C89 'long long' in __SIZE_TYPE__). */
static void define_builtin(mcc_preprocessor_t *pp, const char *name, const char *value)
{
    define_from(pp, name, value, MCC_BUILTIN_SOURCE);
}

void mcc_preprocessor_undef(mcc_preprocessor_t *pp, const char *name)
{
    unsigned h = pp_hash_string(name) % pp->macro_table_size;
    mcc_macro_t **p = &pp->macros[h];
    while (*p) {
        if (strcmp((*p)->name, name) == 0) {
            *p = (*p)->next;
            return;
        }
        p = &(*p)->next;
    }
}

mcc_macro_t *mcc_preprocessor_lookup_macro(mcc_preprocessor_t *pp, const char *name)
{
    return pp_lookup_macro(pp, name);
}

bool mcc_preprocessor_is_defined(mcc_preprocessor_t *pp, const char *name)
{
    /* Names the preprocessor expands itself, in no macro table but defined
     * all the same: __FILE__ and __LINE__ (pp_predefined_token),
     * __has_include and __has_c_attribute (#if). */
    static const char *const builtins[] = {"__FILE__", "__LINE__", "__has_include", "__has_c_attribute"};
    for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++)
        if (strcmp(name, builtins[i]) == 0)
            return true;
    return pp_lookup_macro(pp, name) != NULL;
}

/* ============================================================
 * Builtin Macros
 * ============================================================ */

void pp_define_standard_macros(mcc_preprocessor_t *pp)
{
    /* Get predefined macros for the current C standard */
    size_t count;
    const mcc_predefined_macro_t *macros = mcc_c_std_get_predefined_macros(
        mcc_ctx_get_std(pp->ctx), &count);
    
    for (size_t i = 0; i < count; i++) {
        define_builtin(pp, macros[i].name, macros[i].value);
    }
    for (const mcc_predefined_macro_t *m = mcc_c_std_get_gnu_macros(mcc_ctx_get_std(pp->ctx)); m->name; m++)
        define_builtin(pp, m->name, m->value);
    
    /* Compiler identification */
    define_builtin(pp, "__MCC__", "1");
    const mcc_target_model_t *model = mcc_target_model(pp->ctx->options.arch);
    define_builtin(pp, "__SIZE_TYPE__", model->size_type);
    define_builtin(pp, "__PTRDIFF_TYPE__", model->ptrdiff_type);
    define_builtin(pp, "__WCHAR_TYPE__", model->wchar_type);
    if (model->char_is_unsigned)
        define_builtin(pp, "__CHAR_UNSIGNED__", "1");
    /* The most an object on the stack may be aligned to, as ANVIL states it
     * for the target (anvil_ctx_max_stack_alignment). */
    anvil_ctx_t *target = mcc_target_context(pp->ctx);
    if (target) {
        char alignment[32];
        snprintf(alignment, sizeof(alignment), "%zu", anvil_ctx_max_stack_alignment(target));
        define_builtin(pp, "__MCC_MAX_STACK_ALIGNMENT__", alignment);
        anvil_cpu_model_t cpu = anvil_ctx_get_cpu(target);
        anvil_cpu_features_t features = anvil_ctx_get_cpu_features(target);
        for (size_t i = 0; i < model->cpu_macro_count; i++) {
            const mcc_cpu_macro_t *macro = &model->cpu_macros[i];
            if ((macro->cpu == ANVIL_CPU_GENERIC || macro->cpu == cpu) && (features & macro->needs) == macro->needs && !(features & macro->excludes))
                define_builtin(pp, macro->name, "1");
        }
        anvil_ctx_destroy(target);
    }
    for (size_t i = 0; i < model->macro_count; i++)
    {
        define_builtin(pp, model->macros[i].name, model->macros[i].value);
    }

    char buf[64];
    snprintf(buf, sizeof(buf), "%d", MCC_VERSION_MAJOR);
    define_builtin(pp, "__MCC_VERSION_MAJOR__", buf);
    snprintf(buf, sizeof(buf), "%d", MCC_VERSION_MINOR);
    define_builtin(pp, "__MCC_VERSION_MINOR__", buf);
    
    /* Date and time (set at preprocessing time) */
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    
    static const char *months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    snprintf(buf, sizeof(buf), "\"%s %2d %d\"",
             months[tm->tm_mon], tm->tm_mday, tm->tm_year + 1900);
    define_builtin(pp, "__DATE__", buf);
    
    snprintf(buf, sizeof(buf), "\"%02d:%02d:%02d\"",
             tm->tm_hour, tm->tm_min, tm->tm_sec);
    define_builtin(pp, "__TIME__", buf);
}

void mcc_preprocessor_define_builtins(mcc_preprocessor_t *pp)
{
    pp_define_standard_macros(pp);
}
