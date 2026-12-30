/*
 * MCC - Micro C Compiler
 * Declaration Parser
 * 
 * This file handles parsing of C declarations:
 * - Variable declarations
 * - Function declarations/definitions
 * - Typedef declarations
 * - Struct/union/enum declarations
 * - Initializers
 */

#include "parse_internal.h"

/* ============================================================
 * Initializer Parsing
 * ============================================================ */

mcc_ast_node_t *parse_initializer(mcc_parser_t *p)
{
    mcc_location_t loc = p->peek->location;
    
    if (parse_match(p, TOK_LBRACE)) {
        /* Initializer list { ... } */
        int errors = mcc_reported_error_count(p->ctx);
        mcc_ast_node_t **exprs = NULL;
        size_t num_exprs = 0;
        size_t cap_exprs = 0;
        
        if (!parse_check(p, TOK_RBRACE)) {
            do {
                mcc_ast_node_t *expr = NULL;
                
                /* C99: Designated initializers */
                if (parse_check(p, TOK_DOT) || parse_check(p, TOK_LBRACKET)) {
                    if (!parse_has_designated_init(p)) {
                        mcc_warning_at(p->ctx, p->peek->location,
                            "designated initializers are a C99 extension");
                    }
                    
                    /* Parse designator list */
                    mcc_ast_node_t *designator = NULL;
                    while (parse_check(p, TOK_DOT) || parse_check(p, TOK_LBRACKET)) {
                        if (parse_match(p, TOK_DOT)) {
                            mcc_token_t *field = parse_expect(p, TOK_IDENT, "field name");
                            mcc_ast_node_t *des = mcc_ast_create(p->ctx, AST_FIELD_DESIGNATOR, field->location);
                            des->data.field_designator.name = mcc_strdup(p->ctx, field->text);
                            des->data.field_designator.next = designator;
                            designator = des;
                        } else if (parse_match(p, TOK_LBRACKET)) {
                            mcc_ast_node_t *index = parse_constant_expr(p);
                            parse_expect(p, TOK_RBRACKET, "]");
                            mcc_ast_node_t *des = mcc_ast_create(p->ctx, AST_INDEX_DESIGNATOR, loc);
                            des->data.index_designator.index = index;
                            des->data.index_designator.next = designator;
                            designator = des;
                        }
                    }
                    parse_expect(p, TOK_ASSIGN, "=");
                    
                    /* Parse initializer value */
                    mcc_ast_node_t *value = parse_initializer(p);
                    
                    expr = mcc_ast_create(p->ctx, AST_DESIGNATED_INIT, loc);
                    expr->data.designated_init.designator = designator;
                    expr->data.designated_init.value = value;
                } else {
                    /* Regular initializer */
                    expr = parse_initializer(p);
                }
                
                if (num_exprs >= cap_exprs) {
                    void *grown = parse_grow_array(p, exprs, num_exprs,
                        &cap_exprs, sizeof(*exprs), 4);
                    if (!grown) return NULL;
                    exprs = grown;
                }
                exprs[num_exprs++] = expr;
                
            } while (parse_match(p, TOK_COMMA) && !parse_check(p, TOK_RBRACE));
        }
        
        parse_close_list(p, errors);
        
        mcc_ast_node_t *init = mcc_ast_create(p->ctx, AST_INIT_LIST, loc);
        init->data.init_list.exprs = exprs;
        init->data.init_list.num_exprs = num_exprs;
        return init;
    } else {
        /* Single expression initializer */
        return parse_assignment_expr(p);
    }
}

/* ============================================================
 * Function Declaration/Definition
 * ============================================================ */


/* ============================================================
 * Variable Declaration
 * ============================================================ */

/* The declaration of the function `name` of type `decl_type` (a function
 * type), with its definition's `body` or none. */
static mcc_ast_node_t *function_declaration(mcc_parser_t *p, mcc_type_t *decl_type, const char *name, const mcc_decl_specs_t *specs,
                                            mcc_location_t loc, mcc_attribute_t *attrs, mcc_ast_node_t *body)
{
    /* Convert mcc_func_param_t linked list to AST node array */
    mcc_ast_node_t **params = NULL;
    size_t num_params = decl_type->data.function.num_params;
    if (num_params > 0 && decl_type->data.function.params) {
        params = mcc_alloc_array(p->ctx, num_params, sizeof(*params));
        if (!params) return NULL;
        mcc_func_param_t *param = decl_type->data.function.params;
        for (size_t i = 0; i < num_params && param; i++, param = param->next) {
            mcc_ast_node_t *param_node = mcc_ast_create(p->ctx, AST_PARAM_DECL, loc);
            if (!param_node) return NULL;
            param_node->data.param_decl.name = param->name;
            param_node->data.param_decl.param_type = param->type;
            params[i] = param_node;
        }
    }

    mcc_ast_node_t *func = mcc_ast_create(p->ctx, AST_FUNC_DECL, loc);
    if (!func) return NULL;
    func->data.func_decl.name = name;
    func->data.func_decl.func_type = decl_type->data.function.return_type;
    func->data.func_decl.params = params;
    func->data.func_decl.num_params = num_params;
    func->data.func_decl.body = body;
    func->data.func_decl.is_definition = body != NULL;
    func->data.func_decl.is_static = (specs->storage == STORAGE_STATIC);
    func->data.func_decl.is_variadic = decl_type->data.function.is_variadic;
    func->data.func_decl.is_oldstyle = decl_type->data.function.is_oldstyle;
    func->data.func_decl.is_inline = specs->is_inline;
    func->data.func_decl.is_noreturn = specs->is_noreturn;
    func->data.func_decl.is_cold = specs->is_cold;
    func->data.func_decl.is_pure = specs->is_pure;
    func->data.func_decl.is_const_call = specs->is_const_call;
    func->data.func_decl.fenv_access = p->fenv_access;
    if (specs->alignment)
        mcc_error_at(p->ctx, loc, "_Alignas on a function");
    func->data.func_decl.attrs = attrs;
    for (mcc_attribute_t *a = attrs; a; a = a->next)
        if (a->kind == MCC_ATTR_NORETURN)
            func->data.func_decl.is_noreturn = true;
    return func;
}

/* The declaration one declarator (`decl_type`, `name`) of a declaration
 * of objects and functions makes: a function's, or an object's with the
 * initializer that follows it.  A function specifier belongs only to a
 * function (C11 6.7.4p2), an initializer only to an object. */
static mcc_ast_node_t *declarator_declaration(mcc_parser_t *p, mcc_type_t *decl_type, const char *name, const mcc_decl_specs_t *specs,
                                              mcc_location_t loc, mcc_attribute_t *attrs)
{
    if (decl_type->kind == TYPE_FUNCTION) {
        if (parse_match(p, TOK_ASSIGN)) {
            mcc_error_at(p->ctx, loc, "function '%s' is initialized like a variable", name ? name : "");
            parse_initializer(p);
        }
        return function_declaration(p, decl_type, name, specs, loc, attrs, NULL);
    }
    if (specs->is_noreturn || specs->is_inline || specs->is_cold || specs->is_pure || specs->is_const_call)
        mcc_error_at(p->ctx, loc, "'%s' applies only to functions", mcc_function_specifier_name(specs));
    mcc_ast_node_t *init = parse_match(p, TOK_ASSIGN) ? parse_initializer(p) : NULL;
    mcc_ast_node_t *var = mcc_ast_create(p->ctx, AST_VAR_DECL, loc);
    if (!var) return NULL;
    var->data.var_decl.name = name;
    var->data.var_decl.var_type = decl_type;
    var->data.var_decl.init = init;
    var->data.var_decl.is_static = (specs->storage == STORAGE_STATIC);
    var->data.var_decl.is_extern = (specs->storage == STORAGE_EXTERN);
    var->data.var_decl.alignment = specs->alignment;
    var->data.var_decl.attrs = attrs;
    return var;
}

/* A declaration of objects, functions or typedef names: the first
 * declarator (`decl_type`, `name`) is parsed; later ones, after commas,
 * start again from the declaration specifiers' type, `base_type`. */
static mcc_ast_node_t *parse_variable_decl_with_attrs(mcc_parser_t *p, mcc_type_t *base_type, mcc_type_t *decl_type,
                                     const char *name, const mcc_decl_specs_t *specs, mcc_location_t loc,
                                     mcc_attribute_t *attrs)
{
    /* Type is already fully parsed by parse_declarator */
    mcc_storage_class_t storage = specs->storage;
    /* Not on a typedef or a register object (C11 6.7.5p2). */
    if (specs->alignment && (storage == STORAGE_TYPEDEF || storage == STORAGE_REGISTER))
        mcc_error_at(p->ctx, loc, "_Alignas on a %s", storage == STORAGE_TYPEDEF ? "typedef" : "register object");
    
    parse_hide_enumerator(p, name, p->typedef_depth);
    /* Handle typedef - register the name */
    if (storage == STORAGE_TYPEDEF) {
        /* Register first typedef name at the current block depth so it can
         * be popped when the enclosing block closes. */
        mcc_typedef_entry_t *entry = mcc_alloc(p->ctx, sizeof(mcc_typedef_entry_t));
        entry->name = name;
        entry->type = decl_type;
        entry->depth = p->typedef_depth;
        entry->next = p->typedefs;
        p->typedefs = entry;

        mcc_ast_node_t *td = mcc_ast_create(p->ctx, AST_TYPEDEF_DECL, loc);
        td->data.typedef_decl.name = name;
        td->data.typedef_decl.type = decl_type;

        /* Several names (typedef int A, *B, **C;): one node each, in a
         * list, so each name's variably modified type is evaluated where
         * it is declared. */
        mcc_ast_node_t **names = NULL;
        size_t num_names = 0, cap_names = 0;
        while (parse_match(p, TOK_COMMA)) {
            if (!num_names) {
                void *grown = parse_grow_array(p, names, num_names, &cap_names, sizeof(*names), 4);
                if (!grown) return NULL;
                names = grown;
                names[num_names++] = td;
            }
            parse_declarator_result_t next_decl = parse_declarator(p, base_type, false);
            if (!next_decl.name || !next_decl.type)
                continue;
            parse_hide_enumerator(p, next_decl.name, p->typedef_depth);
            mcc_typedef_entry_t *next_entry = mcc_alloc(p->ctx, sizeof(mcc_typedef_entry_t));
            next_entry->name = next_decl.name;
            next_entry->type = next_decl.type;
            next_entry->depth = p->typedef_depth;
            next_entry->next = p->typedefs;
            p->typedefs = next_entry;
            if (num_names >= cap_names) {
                void *grown = parse_grow_array(p, names, num_names, &cap_names, sizeof(*names), 4);
                if (!grown) return NULL;
                names = grown;
            }
            mcc_ast_node_t *next_td = mcc_ast_create(p->ctx, AST_TYPEDEF_DECL, loc);
            next_td->data.typedef_decl.name = next_decl.name;
            next_td->data.typedef_decl.type = next_decl.type;
            names[num_names++] = next_td;
        }

        parse_expect(p, TOK_SEMICOLON, ";");
        if (!num_names)
            return td;
        mcc_ast_node_t *list = mcc_ast_create(p->ctx, AST_DECL_LIST, loc);
        list->data.decl_list.decls = names;
        list->data.decl_list.num_decls = num_names;
        return list;
    }
    
    /* The first declaration, then one per declarator after a comma, each
     * from the specifiers' type: int a, b, c; int n, f(int); F f, g; */
    mcc_ast_node_t *first = declarator_declaration(p, decl_type, name, specs, loc, attrs);
    if (!parse_check(p, TOK_COMMA)) {
        parse_expect(p, TOK_SEMICOLON, ";");
        return first;
    }
    mcc_ast_node_t **decls = NULL;
    size_t num_decls = 0;
    size_t cap_decls = 0;
    if (first) {
        void *grown = parse_grow_array(p, decls, num_decls, &cap_decls, sizeof(*decls), 4);
        if (!grown) return NULL;
        decls = grown;
        decls[num_decls++] = first;
    }
    while (parse_match(p, TOK_COMMA)) {
        parse_declarator_result_t next_decl = parse_declarator(p, base_type, false);
        parse_hide_enumerator(p, next_decl.name, p->typedef_depth);
        /* A declarator in error (reported) declares nothing; its
         * initializer is read. */
        if (!next_decl.type) {
            if (parse_match(p, TOK_ASSIGN))
                parse_initializer(p);
            continue;
        }
        mcc_ast_node_t *next = declarator_declaration(p, next_decl.type, next_decl.name, specs, loc, NULL);
        if (!next)
            continue;
        if (num_decls >= cap_decls) {
            void *grown = parse_grow_array(p, decls, num_decls, &cap_decls, sizeof(*decls), 4);
            if (!grown) return NULL;
            decls = grown;
        }
        decls[num_decls++] = next;
    }
    parse_expect(p, TOK_SEMICOLON, ";");
    mcc_ast_node_t *list = mcc_ast_create(p->ctx, AST_DECL_LIST, loc);
    list->data.decl_list.decls = decls;
    list->data.decl_list.num_decls = num_decls;
    return list;
}

/* ============================================================
 * Declaration (main entry point)
 * ============================================================ */

/* Parse a single C23 attribute and return its kind */
static mcc_attr_kind_t parse_attribute_name(const char *name)
{
    if (strcmp(name, "deprecated") == 0) return MCC_ATTR_DEPRECATED;
    if (strcmp(name, "fallthrough") == 0) return MCC_ATTR_FALLTHROUGH;
    if (strcmp(name, "nodiscard") == 0) return MCC_ATTR_NODISCARD;
    if (strcmp(name, "maybe_unused") == 0) return MCC_ATTR_MAYBE_UNUSED;
    if (strcmp(name, "noreturn") == 0) return MCC_ATTR_NORETURN;
    if (strcmp(name, "unsequenced") == 0) return MCC_ATTR_UNSEQUENCED;
    if (strcmp(name, "reproducible") == 0) return MCC_ATTR_REPRODUCIBLE;
    return MCC_ATTR_UNKNOWN;
}

/* Parse C23 attributes [[...]] and return attribute list */
static mcc_attribute_t *parse_attributes(mcc_parser_t *p)
{
    mcc_attribute_t *attrs = NULL;
    mcc_attribute_t *tail = NULL;
    
    while (parse_check(p, TOK_LBRACKET2)) {
        if (!parse_has_feature(p, MCC_FEAT_ATTR_SYNTAX)) {
            mcc_error_at(p->ctx, p->peek->location,
                "C23 attributes are not implemented by MCC");
        }
        parse_advance(p);  /* Skip [[ */
        
        /* Parse attributes inside [[ ]] */
        while (!parse_check(p, TOK_RBRACKET) && !parse_check(p, TOK_EOF)) {
            if (parse_check(p, TOK_IDENT)) {
                mcc_attribute_t *attr = mcc_alloc(p->ctx, sizeof(mcc_attribute_t));
                attr->name = mcc_strdup(p->ctx, p->peek->text);
                attr->kind = parse_attribute_name(p->peek->text);
                attr->message = NULL;
                attr->alignment = 0;
                attr->next = NULL;
                
                parse_advance(p);  /* Consume attribute name */
                
                /* Check for attribute arguments */
                if (parse_match(p, TOK_LPAREN)) {
                    /* Parse attribute argument (e.g., deprecated("message")) */
                    if (parse_check(p, TOK_STRING_LIT)) {
                        attr->message = mcc_strdup(p->ctx, p->peek->literal.string_val.value);
                        parse_advance(p);
                    } else if (parse_check(p, TOK_INT_LIT)) {
                        attr->alignment = (int)p->peek->literal.int_val.value;
                        parse_advance(p);
                    }
                    parse_expect(p, TOK_RPAREN, ")");
                }
                
                /* Add to list */
                if (!attrs) attrs = attr;
                if (tail) tail->next = attr;
                tail = attr;
            }
            
            /* Skip comma between attributes */
            if (!parse_match(p, TOK_COMMA)) {
                break;
            }
        }
        
        parse_expect(p, TOK_RBRACKET, "]");
        parse_expect(p, TOK_RBRACKET, "]");
    }
    
    return attrs;
}

mcc_ast_node_t *parse_static_assert(mcc_parser_t *p, const char **message)
{
    parse_advance(p);
    parse_expect(p, TOK_LPAREN, "(");
    mcc_ast_node_t *expr = parse_constant_expr(p);
    *message = NULL;
    if (!parse_check(p, TOK_RPAREN) || !parse_has_feature(p, MCC_FEAT_STATIC_ASSERT_MSG)) {
        parse_expect(p, TOK_COMMA, ",");
        mcc_token_t *msg = parse_expect(p, TOK_STRING_LIT, "string literal");
        if (msg && msg->type == TOK_STRING_LIT)
            *message = mcc_strdup(p->ctx, msg->literal.string_val.value);
    }
    parse_expect(p, TOK_RPAREN, ")");
    parse_expect(p, TOK_SEMICOLON, ";");
    return expr;
}

mcc_ast_node_t *parse_declaration(mcc_parser_t *p)
{
    mcc_location_t loc = p->peek->location;

    /* C23: Parse attributes [[...]] */
    mcc_attribute_t *attrs = parse_attributes(p);
    
    /* C11: _Static_assert */
    if (parse_check(p, TOK__STATIC_ASSERT) || parse_check(p, TOK_STATIC_ASSERT)) {
        if (!parse_has_static_assert(p)) {
            mcc_error_at(p->ctx, loc,
                "'_Static_assert' requires C11 or later");
            /* Skip to semicolon to recover */
            while (!parse_check(p, TOK_SEMICOLON) && !parse_check(p, TOK_EOF)) {
                parse_advance(p);
            }
            if (parse_check(p, TOK_SEMICOLON)) parse_advance(p);
            return NULL;
        }
        mcc_ast_node_t *node = mcc_ast_create(p->ctx, AST_STATIC_ASSERT, loc);
        node->data.static_assert_decl.expr = parse_static_assert(p, &node->data.static_assert_decl.message);
        return node;
    }
    
    /* The declaration specifiers, in any order (C11 6.7): the type here,
     * the storage class, function specifiers and alignment in `specs`
     * (copied: a declarator's parameters read specifiers of their own). */
    mcc_type_t *base_type = parse_declaration_specifiers(p);
    mcc_decl_specs_t specs = p->specs;
    /* auto and register name automatic storage: no file-scope object has it
     * (C11 6.9p2). */
    if (p->typedef_depth == 0 && (specs.storage == STORAGE_AUTO || specs.storage == STORAGE_REGISTER))
        mcc_error_at(p->ctx, specs.location, "'%s' at file scope", specs.storage == STORAGE_AUTO ? "auto" : "register");

    if (!base_type)
    {
        p->panic_mode = true;
        return NULL;
    }

    /* Parse declarator(s) */
    if (parse_check(p, TOK_SEMICOLON)) {
        /* Type declaration only (e.g., struct definition) */
        parse_advance(p);
        if (specs.alignment)
            mcc_warning_at(p->ctx, loc, "_Alignas in a declaration that declares no object has no effect");
        
        /* Return appropriate declaration node for struct/union/enum */
        if (base_type->kind == TYPE_STRUCT) {
            mcc_ast_node_t *decl = mcc_ast_create(p->ctx, AST_STRUCT_DECL, loc);
            decl->data.struct_decl.tag = base_type->data.record.tag;
            decl->data.struct_decl.fields = NULL; /* Fields stored in type */
            decl->data.struct_decl.num_fields = 0;
            decl->data.struct_decl.is_definition = base_type->data.record.is_complete;
            decl->data.struct_decl.struct_type = base_type;
            return decl;
        } else if (base_type->kind == TYPE_UNION) {
            mcc_ast_node_t *decl = mcc_ast_create(p->ctx, AST_UNION_DECL, loc);
            decl->data.struct_decl.tag = base_type->data.record.tag;
            decl->data.struct_decl.fields = NULL;
            decl->data.struct_decl.num_fields = 0;
            decl->data.struct_decl.is_definition = base_type->data.record.is_complete;
            decl->data.struct_decl.struct_type = base_type;
            return decl;
        } else if (base_type->kind == TYPE_ENUM) {
            mcc_ast_node_t *decl = mcc_ast_create(p->ctx, AST_ENUM_DECL, loc);
            decl->data.enum_decl.tag = base_type->data.enumeration.tag;
            decl->data.enum_decl.enumerators = NULL;
            decl->data.enum_decl.num_enumerators = base_type->data.enumeration.num_constants;
            decl->data.enum_decl.is_definition = base_type->data.enumeration.is_complete;
            decl->data.enum_decl.enum_type = base_type;
            return decl;
        }
        
        /* Other type declarations (e.g., forward declarations) */
        return NULL;
    }
    
    /* Parse declarator (handles complex types like int (*arr)[10]) */
    parse_declarator_result_t decl_result = parse_declarator(p, base_type, false);
    const char *name = decl_result.name;
    mcc_type_t *decl_type = decl_result.type;
    if (!decl_type) {
        p->panic_mode = true;
        return NULL;
    }
    /* GNU attributes may follow a function's declarator. */
    if (decl_type->kind == TYPE_FUNCTION && parse_check(p, TOK_ATTRIBUTE))
        parse_gnu_attributes(p, &specs);

    /* A typedef names a function type, never defines a function: its body
     * is read and dropped after the error. */
    if (decl_type->kind == TYPE_FUNCTION && specs.storage == STORAGE_TYPEDEF && parse_check(p, TOK_LBRACE)) {
        mcc_error_at(p->ctx, loc, "a typedef cannot have a function body");
        parse_compound_stmt(p);
        return NULL;
    }

    /* A function definition: the declaration's only declarator, before its
     * body. */
    if (decl_type->kind == TYPE_FUNCTION && specs.storage != STORAGE_TYPEDEF && parse_check(p, TOK_LBRACE)) {
        /* The declarator of a definition gives the function type itself
         * (C11 6.9.1p2): a typedef name of a function type does not. */
        if (decl_type == base_type)
            mcc_error_at(p->ctx, loc, "a function definition cannot take its type from a typedef name");
        p->fenv_function = p->fenv_access;
        /* The parameters are the body's identifiers (the block
         * parse_compound_stmt opens). */
        for (mcc_func_param_t *param = decl_type->data.function.params; param; param = param->next)
            parse_hide_enumerator(p, param->name, p->typedef_depth + 1);
        mcc_ast_node_t *body = parse_compound_stmt(p);
        mcc_ast_node_t *func = function_declaration(p, decl_type, name, &specs, loc, attrs, body);
        if (func)
            func->data.func_decl.fenv_access = p->fenv_function;
        return func;
    }

    return parse_variable_decl_with_attrs(p, base_type, decl_type, name, &specs, loc, attrs);
}
