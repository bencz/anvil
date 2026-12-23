/*
 * MCC - Micro C Compiler
 * Statement Parser
 * 
 * This file handles parsing of all C statements:
 * - Compound statements { ... }
 * - Selection statements (if, switch)
 * - Iteration statements (while, do, for)
 * - Jump statements (goto, continue, break, return)
 * - Labeled statements (label:, case, default)
 * - Expression statements
 */

#include "parse_internal.h"

/* ============================================================
 * Compound Statement
 * ============================================================ */

static bool for_declares_automatic_objects(const mcc_ast_node_t *decl)
{
    if (!decl)
        return true;
    if (decl->kind == AST_DECL_LIST) {
        for (size_t i = 0; i < decl->data.decl_list.num_decls; i++)
            if (!for_declares_automatic_objects(decl->data.decl_list.decls[i]))
                return false;
        return true;
    }
    return decl->kind == AST_VAR_DECL && !decl->data.var_decl.is_static && !decl->data.var_decl.is_extern;
}

mcc_ast_node_t *parse_compound_stmt(mcc_parser_t *p)
{
    mcc_location_t loc = p->peek->location;
    parse_expect(p, TOK_LBRACE, "{");
    p->sync_depth++;

    /* Enter a new typedef scope. Any `typedef` inside this block will
     * disappear when we hit the matching '}'. */
    parse_typedef_scope_enter(p);
    bool fenv_access = p->fenv_access;

    mcc_ast_node_t **stmts = NULL;
    size_t num_stmts = 0;
    size_t cap_stmts = 0;

    while (!parse_check(p, TOK_RBRACE) && !parse_check(p, TOK_EOF)) {
        mcc_ast_node_t *stmt = NULL;
        mcc_token_t *start = p->peek;

        if (parse_check(p, TOK_PRAGMA_FENV_ACCESS)) {
            parse_fenv_access(p);
            continue;
        }
        if (parse_is_declaration_start(p)) {
            stmt = parse_declaration(p);
        } else {
            stmt = parse_statement(p);
        }
        parse_skip_unconsumed(p, start);

        if (stmt) {
            if (num_stmts >= cap_stmts) {
                void *grown = parse_grow_array(p, stmts, num_stmts,
                    &cap_stmts, sizeof(*stmts), 8);
                if (!grown) return NULL;
                stmts = grown;
            }
            stmts[num_stmts++] = stmt;
        }

        if (p->panic_mode) {
            parse_synchronize(p);
        }
    }

    p->sync_depth--;
    parse_expect(p, TOK_RBRACE, "}");
    p->fenv_access = fenv_access;

    /* Leave the typedef scope: any typedef registered inside this block
     * is popped off the list so later code doesn't see it. */
    parse_typedef_scope_leave(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_COMPOUND_STMT, loc);
    if (!node) return NULL;
    node->data.compound_stmt.stmts = stmts;
    node->data.compound_stmt.num_stmts = num_stmts;
    return node;
}

/* ============================================================
 * If Statement
 * ============================================================ */

mcc_ast_node_t *parse_if_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'if' */
    
    parse_expect(p, TOK_LPAREN, "(");
    mcc_ast_node_t *cond = parse_expression(p);
    parse_expect(p, TOK_RPAREN, ")");
    
    mcc_ast_node_t *then_stmt = parse_statement(p);
    mcc_ast_node_t *else_stmt = NULL;
    
    if (parse_match(p, TOK_ELSE)) {
        else_stmt = parse_statement(p);
    }
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_IF_STMT, tok->location);
    node->data.if_stmt.cond = cond;
    node->data.if_stmt.then_stmt = then_stmt;
    node->data.if_stmt.else_stmt = else_stmt;
    return node;
}

/* ============================================================
 * While Statement
 * ============================================================ */

mcc_ast_node_t *parse_while_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'while' */
    
    parse_expect(p, TOK_LPAREN, "(");
    mcc_ast_node_t *cond = parse_expression(p);
    parse_expect(p, TOK_RPAREN, ")");
    
    mcc_ast_node_t *body = parse_statement(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_WHILE_STMT, tok->location);
    node->data.while_stmt.cond = cond;
    node->data.while_stmt.body = body;
    return node;
}

/* ============================================================
 * Do-While Statement
 * ============================================================ */

mcc_ast_node_t *parse_do_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'do' */
    
    mcc_ast_node_t *body = parse_statement(p);
    
    parse_expect(p, TOK_WHILE, "while");
    parse_expect(p, TOK_LPAREN, "(");
    mcc_ast_node_t *cond = parse_expression(p);
    parse_expect(p, TOK_RPAREN, ")");
    parse_expect(p, TOK_SEMICOLON, ";");
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_DO_STMT, tok->location);
    node->data.do_stmt.body = body;
    node->data.do_stmt.cond = cond;
    return node;
}

/* ============================================================
 * For Statement
 * ============================================================ */

mcc_ast_node_t *parse_for_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'for' */
    
    parse_expect(p, TOK_LPAREN, "(");
    /* A for statement is a block (C11 6.8.5p5): what its declaration
     * names ends with it. */
    parse_typedef_scope_enter(p);
    
    mcc_ast_node_t *init = NULL;
    mcc_ast_node_t *init_decl = NULL;
    
    if (!parse_check(p, TOK_SEMICOLON)) {
        /* C99: Check for declaration in for init */
        if (parse_is_declaration_start(p)) {
            if (!parse_has_for_decl(p)) {
                mcc_warning_at(p->ctx, p->peek->location,
                    "declaration in for loop initializer is a C99 extension");
            }
            /* Parse declaration (without trailing semicolon check - 
               parse_declaration handles it) */
            init_decl = parse_declaration(p);
            /* Only automatic objects: no static, extern or typedef there
             * (C11 6.8.5p3). */
            if (!for_declares_automatic_objects(init_decl))
                mcc_error_at(p->ctx, init_decl ? init_decl->location : p->peek->location, "a for-loop declaration declares only automatic objects");
            /* Declaration already consumed semicolon, so skip the expect below */
            goto parse_cond;
        } else {
            init = parse_expression(p);
        }
    }
    parse_expect(p, TOK_SEMICOLON, ";");
    
parse_cond:
    ;
    mcc_ast_node_t *cond = NULL;
    if (!parse_check(p, TOK_SEMICOLON)) {
        cond = parse_expression(p);
    }
    parse_expect(p, TOK_SEMICOLON, ";");
    
    mcc_ast_node_t *incr = NULL;
    if (!parse_check(p, TOK_RPAREN)) {
        incr = parse_expression(p);
    }
    parse_expect(p, TOK_RPAREN, ")");
    
    mcc_ast_node_t *body = parse_statement(p);
    parse_typedef_scope_leave(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_FOR_STMT, tok->location);
    node->data.for_stmt.init = init;
    node->data.for_stmt.init_decl = init_decl;
    node->data.for_stmt.cond = cond;
    node->data.for_stmt.incr = incr;
    node->data.for_stmt.body = body;
    return node;
}

/* ============================================================
 * Switch Statement
 * ============================================================ */

mcc_ast_node_t *parse_switch_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'switch' */
    
    parse_expect(p, TOK_LPAREN, "(");
    mcc_ast_node_t *expr = parse_expression(p);
    parse_expect(p, TOK_RPAREN, ")");
    
    mcc_ast_node_t *body = parse_statement(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_SWITCH_STMT, tok->location);
    node->data.switch_stmt.expr = expr;
    node->data.switch_stmt.body = body;
    return node;
}

/* ============================================================
 * Return Statement
 * ============================================================ */

mcc_ast_node_t *parse_return_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'return' */
    
    mcc_ast_node_t *expr = NULL;
    if (!parse_check(p, TOK_SEMICOLON)) {
        expr = parse_expression(p);
    }
    parse_expect(p, TOK_SEMICOLON, ";");
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_RETURN_STMT, tok->location);
    node->data.return_stmt.expr = expr;
    return node;
}

/* ============================================================
 * Goto Statement
 * ============================================================ */

mcc_ast_node_t *parse_goto_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'goto' */
    
    /* GNU: Computed goto (goto *expr) */
    if (parse_match(p, TOK_STAR)) {
        if (!parse_has_label_addr(p)) {
            mcc_error_at(p->ctx, tok->location,
                "computed goto is unavailable: ANVIL IR has no indirect branch");
        }
        mcc_ast_node_t *expr = parse_expression(p);
        parse_expect(p, TOK_SEMICOLON, ";");
        
        mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_GOTO_EXPR, tok->location);
        node->data.goto_expr.expr = expr;
        return node;
    }
    
    mcc_token_t *label = parse_expect(p, TOK_IDENT, "label");
    parse_expect(p, TOK_SEMICOLON, ";");
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_GOTO_STMT, tok->location);
    node->data.goto_stmt.label = mcc_strdup(p->ctx, label->text);
    return node;
}

/* ============================================================
 * Case Statement
 * ============================================================ */

static mcc_ast_node_t *parse_case_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'case' */
    
    mcc_ast_node_t *expr = parse_constant_expr(p);
    
    /* GNU: Case ranges (case 1 ... 5:) */
    mcc_ast_node_t *end_expr = NULL;
    if (parse_match(p, TOK_ELLIPSIS)) {
        if (!parse_has_case_range(p)) {
            mcc_warning_at(p->ctx, tok->location,
                "case range is a GNU extension");
        }
        end_expr = parse_constant_expr(p);
    }
    
    parse_expect(p, TOK_COLON, ":");
    mcc_ast_node_t *stmt = parse_statement(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_CASE_STMT, tok->location);
    node->data.case_stmt.expr = expr;
    node->data.case_stmt.end_expr = end_expr;  /* NULL if not a range */
    node->data.case_stmt.stmt = stmt;
    return node;
}

/* ============================================================
 * Default Statement
 * ============================================================ */

static mcc_ast_node_t *parse_default_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    parse_advance(p); /* consume 'default' */
    
    parse_expect(p, TOK_COLON, ":");
    mcc_ast_node_t *stmt = parse_statement(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_DEFAULT_STMT, tok->location);
    node->data.default_stmt.stmt = stmt;
    return node;
}

/* ============================================================
 * Labeled Statement
 * ============================================================ */

mcc_ast_node_t *parse_labeled_stmt(mcc_parser_t *p)
{
    mcc_token_t *tok = p->peek;
    
    /* We already know it's an identifier followed by ':' */
    parse_advance(p); /* consume identifier */
    parse_advance(p); /* consume ':' */
    
    mcc_ast_node_t *stmt = parse_statement(p);
    
    mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_LABEL_STMT, tok->location);
    node->data.label_stmt.label = mcc_strdup(p->ctx, tok->text);
    node->data.label_stmt.stmt = stmt;
    return node;
}

/* ============================================================
 * Statement (main dispatcher)
 * ============================================================ */

/* Skip C23 attributes [[...]] */
static void skip_attributes(mcc_parser_t *p)
{
    while (parse_check(p, TOK_LBRACKET2)) {
        if (!parse_has_feature(p, MCC_FEAT_ATTR_SYNTAX)) {
            mcc_error_at(p->ctx, p->peek->location,
                "C23 statement attributes are not implemented by MCC");
        }
        parse_skip_attribute_specifier(p);
    }
}

mcc_ast_node_t *parse_statement(mcc_parser_t *p)
{
    /* C23: Skip attributes [[...]] */
    skip_attributes(p);
    
    mcc_token_t *tok = p->peek;
    mcc_ast_node_t *node;
    
    switch (tok->type) {
        case TOK_LBRACE:
            return parse_compound_stmt(p);
            
        case TOK_IF:
            return parse_if_stmt(p);
            
        case TOK_WHILE:
            return parse_while_stmt(p);
            
        case TOK_DO:
            return parse_do_stmt(p);
            
        case TOK_FOR:
            return parse_for_stmt(p);
            
        case TOK_SWITCH:
            return parse_switch_stmt(p);
            
        case TOK_CASE:
            return parse_case_stmt(p);
            
        case TOK_DEFAULT:
            return parse_default_stmt(p);
            
        case TOK_BREAK:
            parse_advance(p);
            parse_expect(p, TOK_SEMICOLON, ";");
            return mcc_ast_create(p->ctx, AST_BREAK_STMT, tok->location);
            
        case TOK_CONTINUE:
            parse_advance(p);
            parse_expect(p, TOK_SEMICOLON, ";");
            return mcc_ast_create(p->ctx, AST_CONTINUE_STMT, tok->location);
            
        case TOK_RETURN:
            return parse_return_stmt(p);
            
        case TOK_GOTO:
            return parse_goto_stmt(p);
            
        case TOK_SEMICOLON:
            /* Null statement */
            parse_advance(p);
            return mcc_ast_create(p->ctx, AST_NULL_STMT, tok->location);

        case TOK_IDENT: {
            /* Check if it's a typedef name - then it's a declaration */
            if (parse_is_typedef_name(p, p->peek->text)) {
                /* C99: Mixed declarations and statements */
                if (!parse_has_mixed_decl(p)) {
                    mcc_warning_at(p->ctx, tok->location,
                        "mixing declarations and code is a C99 extension");
                }
                return parse_declaration(p);
            }

            /* A label is the only expression-statement ambiguity here.  The
             * preprocessor owns a linked token stream, so inspect its next
             * token without consuming the identifier.  The old code consumed
             * the identifier and then reimplemented only postfix and
             * assignment parsing; consequently perfectly ordinary statements
             * such as `a > b ? a : b;` failed at the first binary operator. */
            mcc_token_t *ident_tok = p->peek;
            mcc_token_t *next = mcc_preprocessor_peek(p->pp);
            if (next && next->type == TOK_COLON) {
                parse_advance(p); /* identifier */
                /* It's a label */
                parse_advance(p); /* ':' */
                mcc_ast_node_t *stmt = parse_statement(p);
                
                node = mcc_ast_create(p->ctx, AST_LABEL_STMT, ident_tok->location);
                node->data.label_stmt.label = mcc_strdup(p->ctx, ident_tok->text);
                node->data.label_stmt.stmt = stmt;
                return node;
            }

            /* Not a label: use the canonical expression parser so every
             * precedence level, ternary and comma expression is accepted. */
            mcc_ast_node_t *expr = parse_expression(p);
            parse_expect(p, TOK_SEMICOLON, ";");
            
            node = mcc_ast_create(p->ctx, AST_EXPR_STMT, ident_tok->location);
            node->data.expr_stmt.expr = expr;
            return node;
        }
            
        default: {
            /* Check for declaration at statement position (C99) */
            if (parse_is_declaration_start(p)) {
                if (!parse_has_mixed_decl(p)) {
                    mcc_warning_at(p->ctx, tok->location,
                        "mixing declarations and code is a C99 extension");
                }
                return parse_declaration(p);
            }
            
            /* Expression statement */
            mcc_ast_node_t *expr = parse_expression(p);
            parse_expect(p, TOK_SEMICOLON, ";");
            
            node = mcc_ast_create(p->ctx, AST_EXPR_STMT, tok->location);
            node->data.expr_stmt.expr = expr;
            return node;
        }
    }
}
