/*
 * MCC - Micro C Compiler
 * Parser Main Module
 * 
 * This file contains the public API and core token operations
 * for the parser. The actual parsing logic is split into:
 * - parse_expr.c  - Expression parsing
 * - parse_stmt.c  - Statement parsing
 * - parse_type.c  - Type parsing
 * - parse_decl.c  - Declaration parsing
 */

#include "parse_internal.h"

/* ============================================================
 * Parser Creation/Destruction
 * ============================================================ */

mcc_parser_t *mcc_parser_create(mcc_context_t *ctx, mcc_preprocessor_t *pp)
{
    if (!ctx || !pp) return NULL;
    mcc_parser_t *p = mcc_alloc(ctx, sizeof(mcc_parser_t));
    if (!p) return NULL;
    p->ctx = ctx;
    p->pp = pp;
    p->fenv_access = ctx->options.fp_environment_access;
    p->fenv_function = false;
    p->types = mcc_type_context_create(ctx);
    if (!p->types) return NULL;
    p->current = NULL;
    p->peek = NULL;
    p->symtab = NULL;
    p->struct_types = NULL;
    p->enum_types = NULL;
    p->typedefs = NULL;
    p->typedef_depth = 0;
    p->panic_mode = false;
    p->sync_depth = 0;
    p->parameter_array = false;
    return p;
}

void mcc_parser_destroy(mcc_parser_t *p)
{
    if (p) mcc_type_context_destroy(p->types); /* Arena allocated */
}

/* ============================================================
 * Token Operations
 * ============================================================ */

/* Applies a #pragma pack (GCC's and Microsoft's semantics: a pop with a
 * label restores the cap saved under it, dropping the entries above). */
static void parse_apply_pack(mcc_parser_t *p, const mcc_token_t *tok)
{
    switch (tok->literal.pack.action) {
    case PACK_SET:
        p->pack = tok->literal.pack.value;
        return;
    case PACK_PUSH:
        if (p->pack_depth == p->pack_capacity) {
            size_t capacity = p->pack_capacity ? p->pack_capacity * 2 : 8;
            void *grown = mcc_realloc_array(p->ctx, p->pack_stack, p->pack_capacity, capacity, sizeof(*p->pack_stack));
            if (!grown) {
                mcc_error_at(p->ctx, tok->location, "out of memory for #pragma pack(push)");
                return;
            }
            p->pack_stack = grown;
            p->pack_capacity = capacity;
        }
        p->pack_stack[p->pack_depth].value = p->pack;
        p->pack_stack[p->pack_depth].name = tok->literal.pack.name;
        p->pack_depth++;
        break;
    case PACK_POP: {
        size_t depth = p->pack_depth;
        if (tok->literal.pack.name) {
            while (depth > 0 && !(p->pack_stack[depth - 1].name && strcmp(p->pack_stack[depth - 1].name, tok->literal.pack.name) == 0))
                depth--;
        }
        if (depth == 0) {
            mcc_warning_at(p->ctx, tok->location, "#pragma pack(pop) finds no pushed value");
            break;
        }
        p->pack = p->pack_stack[depth - 1].value;
        p->pack_depth = depth - 1;
        break;
    }
    }
    if (tok->literal.pack.has_value)
        p->pack = tok->literal.pack.value;
}

/* The next token for the parser: line breaks are skipped, and a #pragma
 * pack takes effect where it stands. */
static void parse_fetch(mcc_parser_t *p)
{
    for (;;) {
        p->peek = mcc_preprocessor_next(p->pp);
        if (p->peek->type == TOK_PRAGMA_PACK)
            parse_apply_pack(p, p->peek);
        else if (p->peek->type != TOK_NEWLINE)
            return;
    }
}

mcc_token_t *parse_advance(mcc_parser_t *p)
{
    p->current = p->peek;
    parse_fetch(p);
    return p->current;
}

bool parse_check(mcc_parser_t *p, mcc_token_type_t type)
{
    return p->peek->type == type;
}

bool parse_match(mcc_parser_t *p, mcc_token_type_t type)
{
    if (parse_check(p, type)) {
        parse_advance(p);
        return true;
    }
    return false;
}

void parse_skip_attribute_specifier(mcc_parser_t *p)
{
    int depth = 0;
    do {
        if (parse_check(p, TOK_LBRACKET2))
            depth += 2;
        else if (parse_check(p, TOK_LBRACKET))
            depth++;
        else if (parse_check(p, TOK_RBRACKET))
            depth--;
        parse_advance(p);
    } while (depth > 0 && !parse_check(p, TOK_EOF));
}

mcc_token_t *parse_expect(mcc_parser_t *p, mcc_token_type_t type, const char *msg)
{
    if (parse_check(p, type)) {
        return parse_advance(p);
    }
    
    mcc_error_at(p->ctx, p->peek->location, "expected %s, got '%s'",
                 msg ? msg : mcc_token_type_name(type),
                 mcc_token_to_string(p->peek));
    p->panic_mode = true;
    return p->peek;
}

/* ============================================================
 * Error Recovery
 * ============================================================ */

void parse_synchronize(mcc_parser_t *p)
{
    p->panic_mode = false;
    
    while (p->peek->type != TOK_EOF) {
        if (p->current && p->current->type == TOK_SEMICOLON) return;
        
        switch (p->peek->type) {
            /* The end of the enclosing block or record: its loop reads it.
             * Outside every block and record a '}' closes nothing and is
             * skipped with the run it belongs to. */
            case TOK_RBRACE:
                if (p->sync_depth == 0)
                    break;
                return;
            case TOK_IF:
            case TOK_WHILE:
            case TOK_FOR:
            case TOK_DO:
            case TOK_SWITCH:
            case TOK_RETURN:
            case TOK_BREAK:
            case TOK_CONTINUE:
            case TOK_GOTO:
            case TOK_TYPEDEF:
            case TOK_EXTERN:
            case TOK_STATIC:
            case TOK_AUTO:
            case TOK_REGISTER:
            case TOK_VOID:
            case TOK_CHAR:
            case TOK_SHORT:
            case TOK_INT:
            case TOK_LONG:
            case TOK_FLOAT:
            case TOK_DOUBLE:
            case TOK_STRUCT:
            case TOK_UNION:
            case TOK_ENUM:
                return;
            default:
                break;
        }
        
        parse_advance(p);
    }
}

/* A declaration or statement parsed from `start` consumed no token (a
 * stray '}' or ')' where none can begin): skip the token and resynchronize,
 * or the enclosing loop would report the same token again forever. */
void parse_skip_unconsumed(mcc_parser_t *p, const mcc_token_t *start)
{
    if (p->peek != start || parse_check(p, TOK_EOF))
        return;
    parse_advance(p);
    p->panic_mode = true;
}

/* The '}' closing a brace-enclosed list (an initializer, the enumerators)
 * that began with `errors` errors reported. A missing '}' is reported
 * unless an error inside the list explains it; then the tokens up to that
 * '}' (nested lists balanced) are skipped and it is read, or the skip stops
 * before a ';' outside them: synchronization, which stops before a '}',
 * must never take the list's for a block's or a record's. */
void parse_close_list(mcc_parser_t *p, int errors)
{
    if (parse_match(p, TOK_RBRACE))
        return;
    if (mcc_reported_error_count(p->ctx) == errors)
        parse_expect(p, TOK_RBRACE, "}");
    p->panic_mode = true;
    for (int depth = 0; !parse_check(p, TOK_EOF);) {
        if (parse_check(p, TOK_SEMICOLON) && depth == 0)
            return;
        if (parse_check(p, TOK_RBRACE) && depth-- == 0) {
            parse_advance(p);
            return;
        }
        if (parse_check(p, TOK_LBRACE))
            depth++;
        parse_advance(p);
    }
}

/* ============================================================
 * Public API - Wrapper functions for backward compatibility
 * ============================================================ */

mcc_token_t *mcc_parser_advance(mcc_parser_t *p)
{
    return parse_advance(p);
}

bool mcc_parser_check(mcc_parser_t *p, mcc_token_type_t type)
{
    return parse_check(p, type);
}

bool mcc_parser_match(mcc_parser_t *p, mcc_token_type_t type)
{
    return parse_match(p, type);
}

/* #pragma STDC FENV_ACCESS holds to the end of the compound statement
 * holding it, or of the translation unit; a function reading the FP
 * environment anywhere in its body reads it throughout. */
void parse_fenv_access(mcc_parser_t *p)
{
    mcc_token_t *pragma = parse_advance(p);
    p->fenv_access = strcmp(pragma->text, "ON") == 0 || (strcmp(pragma->text, "DEFAULT") == 0 && p->ctx->options.fp_environment_access);
    p->fenv_function |= p->fenv_access;
}

mcc_token_t *mcc_parser_expect(mcc_parser_t *p, mcc_token_type_t type, const char *msg)
{
    return parse_expect(p, type, msg);
}

void mcc_parser_synchronize(mcc_parser_t *p)
{
    parse_synchronize(p);
}

/* ============================================================
 * Main Parsing Entry Points
 * ============================================================ */

mcc_ast_node_t *mcc_parser_parse(mcc_parser_t *p)
{
    /* Initialize token stream */
    parse_fetch(p);
    
    mcc_ast_node_t **decls = NULL;
    size_t num_decls = 0;
    size_t cap_decls = 0;
    
    while (!parse_check(p, TOK_EOF)) {
        /* Safety valve: stop if we've accumulated enough errors that continuing
         * is counter-productive (each spurious error risks feeding an infinite
         * loop when parse_synchronize can't find a recovery anchor). */
        if (p->ctx->error_count >= MCC_MAX_ERRORS) {
            break;
        }

        /* Outside every block and record, even after a body an error left
         * early. */
        p->sync_depth = 0;
        mcc_token_t *start = p->peek;
        if (parse_check(p, TOK_PRAGMA_FENV_ACCESS)) {
            parse_fenv_access(p);
            continue;
        }
        mcc_ast_node_t *decl = parse_declaration(p);
        parse_skip_unconsumed(p, start);

        if (decl) {
            if (num_decls >= cap_decls) {
                void *grown = parse_grow_array(p, decls, num_decls,
                    &cap_decls, sizeof(*decls), 8);
                if (!grown) return NULL;
                decls = grown;
            }
            decls[num_decls++] = decl;
        }
        
        if (p->panic_mode) {
            parse_synchronize(p);
        }
    }
    
    mcc_ast_node_t *tu = mcc_ast_create(p->ctx, AST_TRANSLATION_UNIT, (mcc_location_t){NULL, 0, 0});
    if (!tu) return NULL;
    tu->data.translation_unit.decls = decls;
    tu->data.translation_unit.num_decls = num_decls;
    return tu;
}

mcc_ast_node_t *mcc_parser_parse_expression(mcc_parser_t *p)
{
    parse_fetch(p);
    return parse_expression(p);
}

mcc_ast_node_t *mcc_parser_parse_statement(mcc_parser_t *p)
{
    parse_fetch(p);
    return parse_statement(p);
}

mcc_ast_node_t *mcc_parser_parse_declaration(mcc_parser_t *p)
{
    parse_fetch(p);
    return parse_declaration(p);
}
