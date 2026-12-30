/*
 * MCC - Micro C Compiler
 * Type Parser
 * 
 * This file handles parsing of C type specifiers:
 * - Basic types (void, char, short, int, long, float, double)
 * - Type qualifiers (const, volatile, restrict)
 * - Storage classes (auto, register, static, extern, typedef)
 * - Derived types (pointers, arrays)
 * - Aggregate types (struct, union, enum)
 * - Typedef names
 */

#include "parse_internal.h"
#include <limits.h>

static mcc_type_t *parse_primitive_layout(mcc_parser_t *p, int type_spec,
                                          int long_count, bool is_signed,
                                          bool is_unsigned)
{
    mcc_type_t *base;
    switch (type_spec) {
        case 1: base = mcc_type_void(p->types); break;
        case 2:
            base = is_unsigned ? mcc_type_uchar(p->types)
                : is_signed ? mcc_type_schar(p->types)
                : mcc_type_char(p->types);
            break;
        case 3: base = is_unsigned ? mcc_type_ushort(p->types)
                                   : mcc_type_short(p->types); break;
        case 4: base = is_unsigned ? mcc_type_uint(p->types)
                                   : mcc_type_int(p->types); break;
        case 5: base = is_unsigned ? mcc_type_ulong(p->types)
                                   : mcc_type_long(p->types); break;
        case 6: base = mcc_type_float(p->types); break;
        case 7: base = long_count > 0 ? mcc_type_long_double(p->types)
                                     : mcc_type_double(p->types); break;
        case 8: base = is_unsigned ? mcc_type_ullong(p->types)
                                   : mcc_type_llong(p->types); break;
        case 9: base = mcc_type_bool(p->types); break;
        default: base = mcc_type_int(p->types); break;
    }
    if (!base) return NULL;
    mcc_type_t *copy = mcc_alloc(p->ctx, sizeof(*copy));
    if (!copy) return NULL;
    *copy = *base;
    return copy;
}

static mcc_type_t *parse_pointer_type(mcc_parser_t *p, mcc_type_t *pointee)
{
    return mcc_type_pointer(p->types, pointee);
}

static mcc_type_t *parse_array_type(mcc_parser_t *p, mcc_type_t *element,
                                    size_t length)
{
    return mcc_type_array(p->types, element, length);
}

static mcc_type_t *parse_function_suffix(mcc_parser_t *p, mcc_type_t *return_type);
static mcc_type_qual_t parse_pointer_qualifiers(mcc_parser_t *p);

/* ============================================================
 * Type Start Detection
 * ============================================================ */

bool parse_is_type_start(mcc_parser_t *p)
{
    switch (p->peek->type) {
        /* Basic types */
        case TOK_VOID:
        case TOK_CHAR:
        case TOK_SHORT:
        case TOK_INT:
        case TOK_LONG:
        case TOK_FLOAT:
        case TOK_DOUBLE:
        case TOK_SIGNED:
        case TOK_UNSIGNED:
        /* Aggregate types */
        case TOK_STRUCT:
        case TOK_UNION:
        case TOK_ENUM:
        /* Type qualifiers */
        case TOK_CONST:
        case TOK_VOLATILE:
            return true;
        
        /* C99: restrict */
        case TOK_RESTRICT:
            return parse_has_restrict(p);
        
        /* C99: _Bool */
        case TOK__BOOL:
            return parse_has_bool(p);
        
        /* C99: _Complex, _Imaginary */
        case TOK__COMPLEX:
        case TOK__IMAGINARY:
            return parse_has_feature(p, MCC_FEAT_COMPLEX);
        
        /* C11: _Atomic */
        case TOK__ATOMIC:
            return parse_has_atomic(p);
        
        /* C23: bool keyword */
        case TOK_BOOL:
            return parse_has_bool_keyword(p);
        
        /* C23: typeof, typeof_unqual. The lexer also maps GNU's
         * __typeof__ to TOK_TYPEOF, so we accept either the C23 flag
         * or the GNU-typeof flag. */
        case TOK_TYPEOF:
        case TOK_TYPEOF_UNQUAL:
            return parse_has_feature(p, MCC_FEAT_TYPEOF) ||
                   parse_has_feature(p, MCC_FEAT_GNU_TYPEOF);
        
        /* Typedef name */
        case TOK_IDENT:
            if (p->symtab) {
                return mcc_symtab_is_typedef(p->symtab, p->peek->text);
            }
            return parse_is_typedef_name(p, p->peek->text);
            
        default:
            return false;
    }
}

/* Where an expression may hold a type name (a cast, sizeof, _Alignof): a
 * declaration specifier there too (a storage class, _Alignas) starts the
 * type name, so it is diagnosed as one rather than as a stray token. */
bool parse_is_type_name_start(mcc_parser_t *p)
{
    switch (p->peek->type) {
        case TOK_TYPEDEF:
        case TOK_EXTERN:
        case TOK_STATIC:
        case TOK_AUTO:
        case TOK_REGISTER:
        case TOK__THREAD_LOCAL:
        case TOK__NORETURN:
        case TOK__ALIGNAS:
            return true;
        case TOK_ALIGNAS:
            return parse_has_alignas(p);
        default:
            return parse_is_type_start(p);
    }
}

/* ============================================================
 * Declaration Start Detection
 * ============================================================ */

bool parse_is_declaration_start(mcc_parser_t *p)
{
    switch (p->peek->type) {
        /* Storage class specifiers */
        case TOK_TYPEDEF:
        case TOK_EXTERN:
        case TOK_STATIC:
        case TOK_AUTO:
        case TOK_REGISTER:
            return true;
        
        /* C99: inline */
        case TOK_INLINE:
            return parse_has_inline(p);
        
        /* C11: _Noreturn, _Thread_local, _Alignas, _Static_assert
         * Always return true so parser can give clear error messages */
        case TOK__NORETURN:
        case TOK__THREAD_LOCAL:
        case TOK__ALIGNAS:
        case TOK__STATIC_ASSERT:
        case TOK_ATTRIBUTE:
            return true;
        
        /* C23: constexpr */
        case TOK_CONSTEXPR:
            return parse_has_constexpr(p);
        
        /* C23: thread_local, alignas, static_assert (without underscore) */
        case TOK_THREAD_LOCAL:
            return parse_has_thread_local(p);
        case TOK_ALIGNAS:
            return parse_has_alignas(p);
        case TOK_STATIC_ASSERT:
            return parse_has_static_assert(p);
        
        /* C23: Attribute syntax [[...]] - could be start of declaration */
        case TOK_LBRACKET2:
            return true;
            
        default:
            return parse_is_type_start(p);
    }
}

/* ============================================================
 * Typedef Name Check
 * ============================================================ */

bool parse_is_typedef_name(mcc_parser_t *p, const char *name)
{
    for (mcc_typedef_entry_t *t = p->typedefs; t; t = t->next) {
        if (strcmp(t->name, name) == 0) {
            return true;
        }
    }
    return false;
}

/* ============================================================
 * Struct/Union Parsing
 * ============================================================ */

mcc_type_t *parse_struct_or_union(mcc_parser_t *p, bool is_union)
{
    mcc_location_t loc = p->peek->location;
    parse_advance(p); /* consume 'struct' or 'union' */
    /* No GNU attribute applies to a record: each is refused as such. */
    if (parse_check(p, TOK_ATTRIBUTE)) {
        mcc_decl_specs_t record = {0};
        parse_gnu_attributes(p, &record);
        if (record.is_cold || record.is_noreturn || record.is_pure || record.is_const_call)
            mcc_error_at(p->ctx, loc, "'%s' applies only to functions", mcc_function_specifier_name(&record));
    }

    /* Get tag name if present */
    const char *tag = NULL;
    if (parse_check(p, TOK_IDENT)) {
        tag = mcc_strdup(p->ctx, p->peek->text);
        parse_advance(p);
    }
    
    mcc_type_t *stype = NULL;
    
    /* The #pragma pack in effect where a definition starts lays it out (as
     * Clang does). */
    size_t pack = p->pack;
    /* Check if this is a definition or reference */
    if (parse_match(p, TOK_LBRACE)) {
        /* A definition completes the type an earlier `struct tag;` or a
         * reference (inside its own body too) created; the tag is known
         * before the body, so `struct node *next` names this type. */
        mcc_type_kind_t kind = is_union ? TYPE_UNION : TYPE_STRUCT;
        for (mcc_struct_entry_t *e = tag ? p->struct_types : NULL; e; e = e->next) {
            if (strcmp(e->tag, tag) == 0) {
                if (e->type->kind == kind && !e->type->data.record.is_complete)
                    stype = e->type;
                break;
            }
        }
        if (!stype) {
            stype = mcc_alloc(p->ctx, sizeof(mcc_type_t));
            if (!stype)
                return NULL;
            stype->kind = kind;
            stype->data.record.tag = tag;
            stype->data.record.unit = p->unit;
            if (tag) {
                mcc_struct_entry_t *entry = mcc_alloc(p->ctx, sizeof(mcc_struct_entry_t));
                if (!entry)
                    return NULL;
                entry->tag = tag;
                entry->type = stype;
                entry->next = p->struct_types;
                p->struct_types = entry;
            }
        }
        stype->data.record.fields = NULL;
        stype->data.record.static_asserts = NULL;
        stype->data.record.num_fields = 0;
        
        /* A record defined in a parameter's type: its members are no
         * parameters. */
        bool parameter_array = p->parameter_array;
        p->parameter_array = false;
        p->sync_depth++;
        mcc_struct_field_t *fields = NULL;
        mcc_struct_field_t *field_tail = NULL;
        mcc_record_assert_t *static_asserts = NULL;
        mcc_record_assert_t *static_assert_tail = NULL;
        int num_fields = 0;
        
        while (!parse_check(p, TOK_RBRACE) && !parse_check(p, TOK_EOF)) {
            mcc_token_t *member_start = p->peek;
            /* C11: _Static_assert in struct */
            if (parse_check(p, TOK__STATIC_ASSERT) || parse_check(p, TOK_STATIC_ASSERT)) {
                if (!parse_has_static_assert(p)) {
                    mcc_warning_at(p->ctx, p->peek->location,
                        "'_Static_assert' is a C11 extension");
                }
                mcc_record_assert_t *record_assert = mcc_alloc(
                    p->ctx, sizeof(*record_assert));
                mcc_ast_node_t *expr = parse_static_assert(p, &record_assert->message);
                record_assert->expr = expr;
                record_assert->location = expr ? expr->location : loc;
                if (!static_asserts) {
                    static_asserts = static_assert_tail = record_assert;
                } else {
                    static_assert_tail->next = record_assert;
                    static_assert_tail = record_assert;
                }
                continue;
            }
            
            /* The specifiers alone: each field declarator adds its own
             * pointers. */
            mcc_type_t *field_base_type = parse_declaration_specifiers(p);
            if (!field_base_type)
                return NULL;
            /* A member takes an alignment, no storage class or function
             * specifier. */
            size_t field_alignment = p->specs.alignment;
            if (p->specs.storage != STORAGE_NONE || p->specs.is_thread_local || mcc_function_specifier_name(&p->specs))
                mcc_error_at(p->ctx, p->specs.location, "a member takes no storage class or function specifier");
            
            /* C11: Anonymous struct/union member */
            if ((field_base_type->kind == TYPE_STRUCT || field_base_type->kind == TYPE_UNION) &&
                parse_check(p, TOK_SEMICOLON)) {
                if (!parse_has_anonymous_struct(p)) {
                    mcc_warning_at(p->ctx, loc,
                        "anonymous struct/union members are a C11 extension");
                }
                parse_advance(p); /* consume ';' */
                
                /* Add anonymous member */
                if (num_fields >= PARSE_MAX_FIELDS) {
                    mcc_error_at(p->ctx, loc,
                                 "record exceeds %d fields", PARSE_MAX_FIELDS);
                    return NULL;
                }
                mcc_struct_field_t *field = mcc_alloc(p->ctx, sizeof(mcc_struct_field_t));
                if (!field) return NULL;
                field->name = NULL; /* Anonymous */
                field->type = field_base_type;
                field->alignment = field_alignment;
                field->next = NULL;
                
                if (!fields) fields = field;
                if (field_tail) field_tail->next = field;
                field_tail = field;
                num_fields++;
                continue;
            }
            
            do {
                mcc_type_t *field_type = field_base_type;
                const char *field_name_str = NULL;
                int bitfield_width = 0;
                bool is_bitfield = false;
                bool dropped = false;
                /* The member's declarator, as any declaration's; an unnamed
                 * bit-field has none.  A member's type is a complete object
                 * type of a size known when the record is laid out, or, last,
                 * an array of unknown size (C11 6.7.2.1p3, 6.7.6.2p2). */
                if (!parse_check(p, TOK_COLON)) {
                    mcc_location_t member_loc = p->peek->location;
                    parse_declarator_result_t member = parse_declarator(p, field_base_type, false);
                    field_name_str = member.name;
                    if (member.type)
                        field_type = member.type;
                    /* The member is left out after the error, so the record is
                     * laid out without a second one. */
                    if (mcc_type_is_function(mcc_type_through_typedefs(field_type))) {
                        mcc_error_at(p->ctx, member_loc, "member '%s' has function type", field_name_str ? field_name_str : "");
                        dropped = true;
                    } else if (mcc_type_is_variably_modified(field_type))
                        mcc_error_at(p->ctx, member_loc, "the array sizes of member '%s' must be integer constant expressions (no variably modified member)",
                                     field_name_str ? field_name_str : "");
                    else if (field_type != field_base_type && field_type->kind == TYPE_ARRAY && field_type->data.array.length == 0) {
                        field_type->data.array.is_flexible = true;
                        if (!parse_has_flexible_array(p))
                            mcc_warning_at(p->ctx, member_loc, "flexible array members are a C99 extension");
                    }
                }
                
                /* A bit-field: its width, an integer constant expression no
                 * greater than its integer type's width; zero only unnamed
                 * (C11 6.7.2.1p4).  Besides _Bool, int and unsigned int,
                 * any integer type, as GCC and Clang take. */
                if (parse_match(p, TOK_COLON)) {
                    is_bitfield = true;
                    mcc_ast_node_t *width_expr = parse_constant_expr(p);
                    int64_t width = 0;
                    mcc_type_t *declared = mcc_type_through_typedefs(field_type);
                    if (!width_expr || !parse_eval_int_constant(p, width_expr, &width)) {
                        mcc_error_at(p->ctx, loc, "a bit-field width must be an integer constant expression");
                    } else if (!declared || !mcc_type_is_integer(declared)) {
                        mcc_error_at(p->ctx, loc, "a bit-field must have an integer type");
                    } else if (width < 0 || (uint64_t)width > (declared->kind == TYPE_BOOL ? 1 : declared->size * CHAR_BIT)) {
                        mcc_error_at(p->ctx, loc, "bit-field width %lld is negative or exceeds its type's width", (long long)width);
                    } else if (width == 0 && field_name_str) {
                        mcc_error_at(p->ctx, loc, "a named bit-field has a zero width");
                    } else {
                        bitfield_width = (int)width;
                        field_type = mcc_type_bitfield(p->types, field_type, bitfield_width);
                    }
                }
                
                /* Back to the comma test: the member declares nothing. */
                if (dropped)
                    continue;
                if (num_fields >= PARSE_MAX_FIELDS) {
                    mcc_error_at(p->ctx, loc,
                                 "record exceeds %d fields", PARSE_MAX_FIELDS);
                    return NULL;
                }
                mcc_struct_field_t *field = mcc_alloc(p->ctx, sizeof(mcc_struct_field_t));
                if (!field) return NULL;
                field->name = field_name_str;
                field->type = field_type;
                field->is_bitfield = is_bitfield;
                field->bitfield_width = bitfield_width;
                /* Never weaker than the member's own alignment (C11
                 * 6.7.5p4); not on a bit-field (6.7.5p2). */
                field->alignment = field_alignment;
                if (field_alignment && is_bitfield)
                    mcc_error_at(p->ctx, loc, "_Alignas on a bit-field");
                else if (field_alignment && field_type && field_alignment < mcc_type_alignof(field_type))
                    mcc_error_at(p->ctx, loc, "_Alignas(%zu) is weaker than the member's alignment (%zu)", field_alignment, mcc_type_alignof(field_type));
                field->next = NULL;
                
                if (!fields) fields = field;
                if (field_tail) field_tail->next = field;
                field_tail = field;
                num_fields++;
                
            } while (parse_match(p, TOK_COMMA));
            
            parse_expect(p, TOK_SEMICOLON, ";");
            parse_skip_unconsumed(p, member_start);
            if (p->panic_mode)
                parse_synchronize(p);
        }
        
        p->sync_depth--;
        parse_expect(p, TOK_RBRACE, "}");
        p->parameter_array = parameter_array;

        stype->data.record.static_asserts = static_asserts;
        if (is_union) {
            if (!mcc_type_complete_union(p->types, stype, fields,
                                         num_fields, pack)) return NULL;
        } else {
            if (!mcc_type_complete_struct(p->types, stype, fields,
                                          num_fields, pack)) return NULL;
        }
    } else if (tag) {
        /* Reference - look up existing type */
        for (mcc_struct_entry_t *e = p->struct_types; e; e = e->next) {
            if (strcmp(e->tag, tag) == 0) {
                stype = e->type;
                break;
            }
        }
        
        if (!stype) {
            /* Forward declaration - create incomplete type */
            stype = mcc_alloc(p->ctx, sizeof(mcc_type_t));
            stype->kind = is_union ? TYPE_UNION : TYPE_STRUCT;
            stype->data.record.tag = tag;
            stype->data.record.unit = p->unit;
            stype->data.record.fields = NULL;
            stype->data.record.static_asserts = NULL;
            stype->data.record.num_fields = 0;
            
            /* Register for later completion */
            mcc_struct_entry_t *entry = mcc_alloc(p->ctx, sizeof(mcc_struct_entry_t));
            entry->tag = tag;
            entry->type = stype;
            entry->next = p->struct_types;
            p->struct_types = entry;
        }
    } else {
        /* Anonymous struct without definition - error */
        mcc_error_at(p->ctx, loc, "anonymous struct/union must have a definition");
        stype = mcc_alloc(p->ctx, sizeof(mcc_type_t));
        stype->kind = TYPE_INT;
    }
    
    return stype;
}

/* ============================================================
 * Enum Parsing
 * ============================================================ */

mcc_type_t *parse_enum(mcc_parser_t *p)
{
    mcc_location_t loc = p->peek->location;
    parse_advance(p); /* consume 'enum' */
    
    /* Get tag name if present */
    const char *tag = NULL;
    if (parse_check(p, TOK_IDENT)) {
        tag = p->peek->text;
        parse_advance(p);
    }
    
    /* A reference is the type the definition made: its enumerators decide
     * a bit-field's signedness. */
    if (tag && !parse_check(p, TOK_LBRACE)) {
        for (struct mcc_enum_tag *e = p->enum_types; e; e = e->next)
            if (strcmp(e->tag, tag) == 0)
                return e->type;
    }

    /* Never bypass the target-aware type constructor: enum has the selected
     * target's exact int layout, including its ABI alignment. */
    mcc_type_t *etype = mcc_type_enum(p->types, tag);
    if (!etype) return NULL;

    if (parse_match(p, TOK_LBRACE)) {
        if (tag) {
            struct mcc_enum_tag *entry = mcc_alloc(p->ctx, sizeof(*entry));
            if (!entry)
                return NULL;
            entry->tag = etype->data.enumeration.tag;
            entry->type = etype;
            entry->depth = p->typedef_depth;
            entry->next = p->enum_types;
            p->enum_types = entry;
        }
        /* Parse enumerators */
        int errors = mcc_reported_error_count(p->ctx);
        int64_t next_value = 0;
        mcc_enum_const_t *constants = NULL;
        mcc_enum_const_t *const_tail = NULL;
        int num_constants = 0;
        
        while (!parse_check(p, TOK_RBRACE) && !parse_check(p, TOK_EOF)) {
            mcc_token_t *name_tok = parse_expect(p, TOK_IDENT, "enumerator name");
            /* The list is closed after the error (parse_close_list). */
            if (name_tok->type != TOK_IDENT)
                break;
            
            int64_t value = next_value;
            if (parse_match(p, TOK_ASSIGN)) {
                mcc_ast_node_t *val_expr = parse_constant_expr(p);
                if (!val_expr || !parse_eval_int_constant(p, val_expr, &value)) {
                    mcc_error_at(p->ctx, name_tok->location,
                                 "enumerator value for '%s' is not an integer "
                                 "constant expression", name_tok->text);
                    value = next_value;
                }
            }
            if (value < INT_MIN || value > INT_MAX) {
                mcc_error_at(p->ctx, name_tok->location,
                             "enumerator value is not representable as int");
            }
            
            /* Create enum constant */
            mcc_enum_const_t *econst = mcc_alloc(p->ctx, sizeof(mcc_enum_const_t));
            if (!econst) return etype;
            econst->name = mcc_strdup(p->ctx, name_tok->text);
            if (!econst->name) return etype;
            econst->value = value;
            econst->next = NULL;

            /* Later bounds and enumerators may refer to it. */
            mcc_enum_entry_t *visible = mcc_alloc(p->ctx, sizeof(*visible));
            if (visible) {
                visible->name = econst->name;
                visible->value = value;
                visible->depth = p->typedef_depth;
                visible->next = p->enumerators;
                p->enumerators = visible;
            }
            
            if (!constants) constants = econst;
            if (const_tail) const_tail->next = econst;
            const_tail = econst;
            if (num_constants == INT_MAX) {
                mcc_fatal(p->ctx, "enum constant count overflow");
                return etype;
            }
            num_constants++;
            
            if (value == INT_MAX) {
                next_value = (int64_t)INT_MAX + 1;
            } else {
                next_value = value + 1;
            }
            
            if (!parse_match(p, TOK_COMMA)) {
                break;
            }
            
            /* C99: Allow trailing comma */
            if (parse_check(p, TOK_RBRACE)) {
                break;
            }
        }
        
        parse_close_list(p, errors);
        
        etype->data.enumeration.constants = constants;
        etype->data.enumeration.num_constants = num_constants;
        mcc_type_complete_enum(etype);
    } else if (!tag) {
        mcc_error_at(p->ctx, loc, "anonymous enum must have a definition");
    }
    
    return etype;
}

/* ============================================================
 * Type Specifier Parsing
 * ============================================================ */

const char *mcc_function_specifier_name(const mcc_decl_specs_t *specs)
{
    return specs->is_noreturn ? "_Noreturn" : specs->is_inline ? "inline" : specs->is_cold ? "cold" : specs->is_pure ? "pure"
         : specs->is_const_call ? "const" : NULL;
}

void parse_gnu_attributes(mcc_parser_t *p, mcc_decl_specs_t *specs)
{
    while (parse_match(p, TOK_ATTRIBUTE)) {
        if (!parse_expect(p, TOK_LPAREN, "(") || !parse_expect(p, TOK_LPAREN, "("))
            return;
        while (!parse_check(p, TOK_RPAREN) && !parse_check(p, TOK_EOF)) {
            /* `const` is a keyword: the attribute's name is that token. */
            if (parse_check(p, TOK_IDENT) || parse_check(p, TOK_CONST)) {
                const char *name = parse_check(p, TOK_CONST) ? "const" : p->peek->text;
                if (strcmp(name, "cold") == 0 || strcmp(name, "__cold__") == 0)
                    specs->is_cold = true;
                else if (strcmp(name, "noreturn") == 0 || strcmp(name, "__noreturn__") == 0)
                    specs->is_noreturn = true;
                else if (strcmp(name, "pure") == 0 || strcmp(name, "__pure__") == 0)
                    specs->is_pure = true;
                else if (strcmp(name, "const") == 0 || strcmp(name, "__const__") == 0)
                    specs->is_const_call = true;
                else if (strcmp(name, "malloc") != 0 && strcmp(name, "__malloc__") != 0)
                    mcc_error_at(p->ctx, p->peek->location, "attribute '%s' is not implemented by MCC", name);
                /* The fresh pointer malloc promises has no ANVIL fact: that attribute changes nothing. */
                parse_advance(p);
                if (parse_check(p, TOK_LPAREN)) {
                    mcc_error_at(p->ctx, p->peek->location, "attribute '%s' takes no arguments", name);
                    return;
                }
            } else if (!parse_check(p, TOK_COMMA)) {
                mcc_error_at(p->ctx, p->peek->location, "expected an attribute name");
                return;
            }
            if (!parse_match(p, TOK_COMMA))
                break;
        }
        if (!parse_expect(p, TOK_RPAREN, ")") || !parse_expect(p, TOK_RPAREN, ")"))
            return;
    }
}

/* An alignment specifier, `_Alignas` or `alignas` already read: ( type-name
 * ) gives that type's alignment, ( constant-expression ) its value (0: no
 * effect, C11 6.7.5p6); the strictest of a declaration's specifiers wins. */
static void parse_alignment_specifier(mcc_parser_t *p, mcc_decl_specs_t *specs)
{
    mcc_location_t loc = p->current->location;
    parse_expect(p, TOK_LPAREN, "(");
    int64_t value = 0;
    if (parse_is_type_start(p)) {
        mcc_type_t *base = parse_type_specifier(p);
        mcc_type_t *type = base ? parse_abstract_declarator(p, base) : NULL;
        value = type ? (int64_t)mcc_type_alignof(type) : 0;
        if (type && !mcc_type_is_complete(type))
            mcc_error_at(p->ctx, loc, "alignment of an incomplete type");
    } else {
        mcc_ast_node_t *expr = parse_constant_expr(p);
        if (expr && !parse_eval_int_constant(p, expr, &value)) {
            mcc_error_at(p->ctx, loc, "alignment must be an integer constant expression");
            value = 0;
        }
    }
    parse_expect(p, TOK_RPAREN, ")");
    if (value < 0 || (value & (value - 1)) != 0) {
        mcc_error_at(p->ctx, loc, "requested alignment %lld is not a power of two", (long long)value);
        value = 0;
    }
    if ((size_t)value > specs->alignment)
        specs->alignment = (size_t)value;
}

/* A storage-class specifier (C11 6.7.1p2: at most one, but
 * _Thread_local with static or extern). */
static void parse_storage_class(mcc_parser_t *p, mcc_decl_specs_t *specs, mcc_storage_class_t storage)
{
    mcc_location_t loc = p->peek->location;
    parse_advance(p);
    if (storage == STORAGE_THREAD_LOCAL) {
        if (specs->is_thread_local)
            mcc_error_at(p->ctx, loc, "duplicate '_Thread_local'");
        else if (specs->storage != STORAGE_NONE && specs->storage != STORAGE_STATIC && specs->storage != STORAGE_EXTERN)
            mcc_error_at(p->ctx, loc, "_Thread_local can only combine with static or extern");
        specs->is_thread_local = true;
        if (specs->storage == STORAGE_NONE)
            specs->storage = STORAGE_THREAD_LOCAL;
        return;
    }
    if (specs->storage != STORAGE_NONE && !(specs->storage == STORAGE_THREAD_LOCAL && (storage == STORAGE_STATIC || storage == STORAGE_EXTERN))) {
        mcc_error_at(p->ctx, loc, "multiple storage classes in declaration specifiers");
        return;
    }
    if (specs->is_thread_local && storage != STORAGE_STATIC && storage != STORAGE_EXTERN) {
        mcc_error_at(p->ctx, loc, "_Thread_local can only combine with static or extern");
        return;
    }
    specs->storage = storage;
}

/* Declaration specifiers (C11 6.7): storage-class, type and function
 * specifiers, type qualifiers and alignment specifiers, in any order.
 * Returns the type; the storage class, function specifiers and alignment
 * go to p->specs for the construct the specifiers begin. */
/* The type-specifier keywords, counted in any order. */
enum {
    WORD_VOID, WORD_CHAR, WORD_SHORT, WORD_INT, WORD_LONG, WORD_FLOAT, WORD_DOUBLE, WORD_SIGNED, WORD_UNSIGNED, WORD_BOOL, WORD_COMPLEX,
    WORD_IMAGINARY, WORD_COUNT
};
static const char *const word_names[WORD_COUNT] = {"void",   "char",     "short", "int",      "long",      "float",
                                                   "double", "signed",   "unsigned", "_Bool", "_Complex", "_Imaginary"};

static bool words_beyond(const int *words, unsigned allowed)
{
    for (int w = 0; w < WORD_COUNT; w++)
        if (words[w] && !(allowed & (1u << w)))
            return true;
    return false;
}

/* The basic type the keywords name (C11 6.7.2p2): void, char, short, int,
 * long, long long, float, double, long double or _Bool (`type_spec` and
 * `long_count` as parse_primitive_layout takes them, 0 for none), signed or
 * unsigned with an integer type, _Complex with a floating one.  Any other
 * multiset is diagnosed. */
static int basic_type_of(mcc_parser_t *p, const int *words, mcc_location_t loc, int *long_count)
{
#define WORD(w) (1u << (w))
    for (int w = 0; w < WORD_COUNT; w++) {
        if (words[w] > (w == WORD_LONG ? 2 : 1)) {
            mcc_error_at(p->ctx, loc, "duplicate '%s' in declaration specifiers", word_names[w]);
            return 0;
        }
    }
    unsigned sign = WORD(WORD_SIGNED) | WORD(WORD_UNSIGNED);
    unsigned complex = WORD(WORD_COMPLEX) | WORD(WORD_IMAGINARY);
    int type_spec;
    unsigned allowed;
    *long_count = words[WORD_LONG];
    if (words[WORD_VOID]) {
        type_spec = 1;
        allowed = WORD(WORD_VOID);
    } else if (words[WORD_BOOL]) {
        type_spec = 9;
        allowed = WORD(WORD_BOOL);
    } else if (words[WORD_CHAR]) {
        type_spec = 2;
        allowed = WORD(WORD_CHAR) | sign;
    } else if (words[WORD_SHORT]) {
        type_spec = 3;
        allowed = WORD(WORD_SHORT) | WORD(WORD_INT) | sign;
    } else if (words[WORD_FLOAT]) {
        type_spec = 6;
        allowed = WORD(WORD_FLOAT) | complex;
    } else if (words[WORD_DOUBLE]) {
        /* long double: one long */
        type_spec = 7;
        allowed = WORD(WORD_DOUBLE) | complex | (words[WORD_LONG] == 1 ? WORD(WORD_LONG) : 0);
    } else if (words[WORD_LONG]) {
        type_spec = words[WORD_LONG] == 1 ? 5 : 8;
        allowed = WORD(WORD_LONG) | WORD(WORD_INT) | sign;
    } else if (words[WORD_INT] || words[WORD_SIGNED] || words[WORD_UNSIGNED]) {
        type_spec = 4;
        allowed = WORD(WORD_INT) | sign;
    } else if (words[WORD_COMPLEX] || words[WORD_IMAGINARY]) {
        /* _Complex alone: double _Complex */
        type_spec = 7;
        allowed = complex;
    } else {
        return 0;
    }
#undef WORD
    if (words_beyond(words, allowed) || (words[WORD_SIGNED] && words[WORD_UNSIGNED])) {
        mcc_error_at(p->ctx, loc, "invalid combination of type specifiers");
        return 0;
    }
    return type_spec;
}

mcc_type_t *parse_declaration_specifiers(mcc_parser_t *p)
{
    mcc_decl_specs_t specs = {.storage = STORAGE_NONE, .location = p->peek->location};
    int words[WORD_COUNT] = {0};
    bool is_const = false;
    bool is_volatile = false;
    bool is_restrict = false;
    bool is_atomic = false;

    /* A struct, union, enum, typedef name or typeof (its type). */
    mcc_type_t *named = NULL;
    int named_count = 0;
    bool failed = false;

    for (bool more = true; more;) {
        switch (p->peek->type) {
            case TOK_TYPEDEF:
                parse_storage_class(p, &specs, STORAGE_TYPEDEF);
                continue;
            case TOK_EXTERN:
                parse_storage_class(p, &specs, STORAGE_EXTERN);
                continue;
            case TOK_STATIC:
                parse_storage_class(p, &specs, STORAGE_STATIC);
                continue;
            case TOK_AUTO:
                parse_storage_class(p, &specs, STORAGE_AUTO);
                continue;
            case TOK_REGISTER:
                parse_storage_class(p, &specs, STORAGE_REGISTER);
                continue;
            case TOK__THREAD_LOCAL:
            case TOK_THREAD_LOCAL:
                /* Thread storage has no lowering: refused in every mode. */
                if (!parse_has_thread_local(p))
                    mcc_error_at(p->ctx, p->peek->location, "'_Thread_local' (thread storage) is not implemented by MCC");
                parse_storage_class(p, &specs, STORAGE_THREAD_LOCAL);
                continue;
            case TOK__ALIGNAS:
            case TOK_ALIGNAS:
                /* `_Alignas`, a reserved spelling, in every language mode
                 * (as GCC and Clang take it): headers align with it. */
                parse_advance(p);
                parse_alignment_specifier(p, &specs);
                continue;
            case TOK_CONST:
                parse_advance(p);
                is_const = true;
                continue;
            case TOK_VOLATILE:
                parse_advance(p);
                is_volatile = true;
                continue;
            case TOK_RESTRICT:
                if (!parse_has_restrict(p)) {
                    mcc_warning_at(p->ctx, p->peek->location,
                        "'restrict' is a C99 extension");
                }
                parse_advance(p);
                is_restrict = true;
                continue;
            case TOK_INLINE:
                if (!parse_has_inline(p)) {
                    mcc_warning_at(p->ctx, p->peek->location,
                        "'inline' is a C99 extension");
                }
                parse_advance(p);
                specs.is_inline = true;
                continue;
            case TOK__NORETURN:
                if (!parse_has_noreturn(p)) {
                    mcc_error_at(p->ctx, p->peek->location,
                        "'_Noreturn' requires C11 or later");
                }
                parse_advance(p);
                specs.is_noreturn = true;
                continue;
            case TOK_ATTRIBUTE:
                parse_gnu_attributes(p, &specs);
                continue;
            case TOK__ATOMIC:
                if (!parse_has_atomic(p)) {
                    mcc_error_at(p->ctx, p->peek->location,
                        "atomic semantics are not implemented by MCC");
                }
                parse_advance(p);
                /* _Atomic has two forms: _Atomic type-name (a qualifier) and
                 * _Atomic(type-name) (a specifier: the qualified type). */
                if (parse_match(p, TOK_LPAREN)) {
                    mcc_type_t *inner = parse_type_specifier(p);
                    parse_expect(p, TOK_RPAREN, ")");
                    if (!inner)
                        failed = true;
                    else
                        named = mcc_type_qualified(p->types, inner, inner->qualifiers | QUAL_ATOMIC);
                    named_count++;
                    continue;
                }
                is_atomic = true;
                continue;
            case TOK_UNSIGNED:
                parse_advance(p);
                words[WORD_UNSIGNED]++;
                continue;
            case TOK_SIGNED:
                parse_advance(p);
                words[WORD_SIGNED]++;
                continue;
            case TOK_VOID:
                parse_advance(p);
                words[WORD_VOID]++;
                continue;
            case TOK_CHAR:
                parse_advance(p);
                words[WORD_CHAR]++;
                continue;
            case TOK_SHORT:
                parse_advance(p);
                words[WORD_SHORT]++;
                continue;
            case TOK_INT:
                parse_advance(p);
                words[WORD_INT]++;
                continue;
            case TOK_LONG: {
                parse_advance(p);
                const char *source = p->current->location.filename;
                if (++words[WORD_LONG] == 2 && !parse_has_long_long(p) && !(source && strcmp(source, MCC_BUILTIN_SOURCE) == 0))
                    mcc_warning_at(p->ctx, p->current->location, "'long long' is a C99 extension");
                continue;
            }
            case TOK_FLOAT:
                parse_advance(p);
                words[WORD_FLOAT]++;
                continue;
            case TOK_DOUBLE:
                parse_advance(p);
                words[WORD_DOUBLE]++;
                continue;
            case TOK__BOOL:
                if (!parse_has_bool(p)) {
                    mcc_warning_at(p->ctx, p->peek->location,
                        "'_Bool' is a C99 extension");
                }
                parse_advance(p);
                words[WORD_BOOL]++;
                continue;
            case TOK__COMPLEX:
                if (!parse_has_feature(p, MCC_FEAT_COMPLEX)) {
                    mcc_error_at(p->ctx, p->current->location,
                        "'_Complex' is not implemented by MCC");
                }
                parse_advance(p);
                words[WORD_COMPLEX]++;
                continue;
            case TOK__IMAGINARY:
                if (!parse_has_feature(p, MCC_FEAT_IMAGINARY)) {
                    mcc_error_at(p->ctx, p->current->location,
                        "'_Imaginary' is not implemented by MCC");
                }
                parse_advance(p);
                words[WORD_IMAGINARY]++;
                continue;
            case TOK_BOOL:
                if (!parse_has_bool_keyword(p)) {
                    mcc_warning_at(p->ctx, p->peek->location,
                        "'bool' as keyword is a C23 extension");
                }
                parse_advance(p);
                words[WORD_BOOL]++;
                continue;
            case TOK_TYPEOF:
            case TOK_TYPEOF_UNQUAL: {
                bool is_unqual = (p->peek->type == TOK_TYPEOF_UNQUAL);
                if (!parse_has_feature(p, MCC_FEAT_TYPEOF) &&
                    !parse_has_feature(p, MCC_FEAT_GNU_TYPEOF)) {
                    mcc_warning_at(p->ctx, p->peek->location,
                        "'typeof' is a C23 extension");
                }
                parse_advance(p);
                parse_expect(p, TOK_LPAREN, "(");

                mcc_type_t *result_type;
                if (parse_is_type_start(p)) {
                    result_type = parse_type_specifier(p);
                    if (result_type && is_unqual)
                        result_type = mcc_type_qualified(p->types, result_type, QUAL_NONE);
                } else {
                    /* typeof(expression) is unevaluated, but its type cannot
                     * generally be known until semantic analysis has populated
                     * the surrounding scope: a deferred type, this
                     * declaration's own. */
                    mcc_ast_node_t *expr = parse_expression(p);
                    result_type = mcc_alloc(p->ctx, sizeof(mcc_type_t));
                    if (result_type) {
                        result_type->kind = TYPE_TYPEOF_EXPR;
                        result_type->data.typeof_expr.expr = expr;
                        result_type->data.typeof_expr.unqualified = is_unqual;
                    }
                }
                parse_expect(p, TOK_RPAREN, ")");
                if (!result_type)
                    failed = true;
                named = result_type;
                named_count++;
                continue;
            }
            case TOK_STRUCT:
            case TOK_UNION: {
                bool is_union = (p->peek->type == TOK_UNION);
                named = parse_struct_or_union(p, is_union);
                named_count++;
                failed |= named == NULL;
                continue;
            }
            case TOK_ENUM:
                named = parse_enum(p);
                named_count++;
                failed |= named == NULL;
                continue;
            default:
                /* A typedef name, where no type is written yet (after one,
                 * an identifier is the declarator's). */
                if (p->peek->type == TOK_IDENT && !named && !words_beyond(words, 0)) {
                    mcc_typedef_entry_t *t = p->typedefs;
                    while (t && strcmp(t->name, p->peek->text) != 0)
                        t = t->next;
                    if (t) {
                        parse_advance(p);
                        named = t->type;
                        named_count++;
                        continue;
                    }
                }
                more = false;
                break;
        }
    }

    p->specs = specs;
    if (failed)
        return NULL;

    mcc_type_qual_t quals = (is_const ? QUAL_CONST : QUAL_NONE) | (is_volatile ? QUAL_VOLATILE : QUAL_NONE) |
                            (is_restrict ? QUAL_RESTRICT : QUAL_NONE) | (is_atomic ? QUAL_ATOMIC : QUAL_NONE);
    if (named) {
        if (words_beyond(words, 0) || named_count > 1)
            mcc_error_at(p->ctx, specs.location, "two or more data types in declaration specifiers");
        /* The written qualifiers add to the named type's (a qualified
         * copy, a variant for a struct, union or enum: the type is shared);
         * the deferred typeof node is this declaration's own. */
        if (named->kind == TYPE_TYPEOF_EXPR) {
            named->qualifiers |= quals;
            return named;
        }
        return quals ? mcc_type_qualified(p->types, named, named->qualifiers | quals) : named;
    }

    int long_count = 0;
    int type_spec = basic_type_of(p, words, specs.location, &long_count);
    bool is_complex = words[WORD_COMPLEX] != 0;
    bool is_signed = words[WORD_SIGNED] != 0;
    bool is_unsigned = words[WORD_UNSIGNED] != 0;
    
    /* Create a type whose primitive layout comes from the selected target's
     * Anvil DataLayout. */
    mcc_type_t *type = NULL;
    
    /* Handle _Complex types */
    if (is_complex) {
        mcc_type_t *base = type_spec == 6
            ? mcc_type_complex_float(p->types)
            : long_count > 0
                ? mcc_type_complex_ldouble(p->types)
                : mcc_type_complex_double(p->types);
        type = mcc_alloc(p->ctx, sizeof(*type));
        if (!type || !base) return NULL;
        *type = *base;
    } else {
        type = parse_primitive_layout(p, type_spec, long_count,
                                      is_signed, is_unsigned);
        if (!type) return NULL;
    }
    
    /* Handle long double _Complex specially */
    if (is_complex && long_count > 0 && type_spec == 7) {
        type->kind = TYPE_COMPLEX_LDOUBLE;
    }
    if (!is_complex && long_count > 0 && type_spec == 7) {
        mcc_error_at(p->ctx, p->current ? p->current->location
                                        : p->peek->location,
                     "'long double' ABI lowering is not implemented by MCC");
    }
    
    type->qualifiers |= quals;
    return type;
}

/* Specifiers that only a declaration takes (a storage class, a function
 * specifier, an alignment) in a type name, or a parameter's (which takes
 * `register` only, C11 6.7.6.3p2). */
static void reject_declaration_specifiers(mcc_parser_t *p, bool parameter)
{
    const mcc_decl_specs_t *specs = &p->specs;
    bool storage = specs->storage != STORAGE_NONE && !(parameter && specs->storage == STORAGE_REGISTER);
    if (storage || specs->is_thread_local || mcc_function_specifier_name(specs))
        mcc_error_at(p->ctx, specs->location, parameter ? "a parameter takes no storage class but 'register' and no function specifier"
                                                        : "a type name takes no storage class or function specifier");
    if (specs->alignment)
        mcc_error_at(p->ctx, specs->location, parameter ? "_Alignas on a parameter" : "_Alignas in a type name");
}

mcc_type_t *parse_type_specifier(mcc_parser_t *p)
{
    mcc_type_t *type = parse_declaration_specifiers(p);
    if (!type)
        return NULL;
    reject_declaration_specifiers(p, false);
    while (parse_match(p, TOK_STAR)) {
        type = parse_pointer_type(p, type);
        type->qualifiers |= parse_pointer_qualifiers(p);
    }
    return type;
}

/* ============================================================
 * Abstract Declarator (for casts and sizeof)
 * 
 * C declarator syntax is "inside-out":
 *   int *p         -> pointer to int
 *   int a[10]      -> array of 10 ints
 *   int (*p)[10]   -> pointer to array of 10 ints
 *   int (*f)(int)  -> pointer to function returning int
 * ============================================================ */

/* Parse pointer qualifiers after * */
static mcc_type_qual_t parse_pointer_qualifiers(mcc_parser_t *p)
{
    mcc_type_qual_t quals = QUAL_NONE;
    while (1) {
        if (parse_match(p, TOK_CONST)) {
            quals |= QUAL_CONST;
        } else if (parse_match(p, TOK_VOLATILE)) {
            quals |= QUAL_VOLATILE;
        } else if (parse_has_restrict(p) && parse_match(p, TOK_RESTRICT)) {
            quals |= QUAL_RESTRICT;
        } else {
            break;
        }
    }
    return quals;
}

/* An array of `length` elements, of unknown size (`unsized`: []), or a VLA
 * whose count `length_expr` gives at run time (no static size). */
static mcc_type_t *parse_array_derivation(mcc_parser_t *p, mcc_type_t *element, size_t length, bool unsized, bool is_vla,
                                          mcc_ast_node_t *length_expr)
{
    mcc_type_t *arr = unsized ? mcc_type_incomplete_array(p->types, element) : parse_array_type(p, element, length);
    if (!arr)
        return NULL;
    arr->data.array.is_vla = is_vla;
    arr->data.array.length_expr = length_expr;
    if (is_vla)
        arr->size = 0;
    return arr;
}

/*
 * Parse every array suffix [..][..]... following a declarator and build the
 * array type inside out: T x[2][3] is an array of 2 arrays of 3 T.  A
 * runtime bound makes a VLA (its expression kept for the codegen); [*] is
 * a VLA of unspecified size; `static` and qualifiers inside the brackets
 * are accepted in a parameter declarator and reported elsewhere.  Returns
 * element_type unchanged when no suffix follows, and the type built so far
 * after an error the array type reported (an incomplete element, an
 * overflowing size), and element_type past PARSE_MAX_ARRAY_DIMS dimensions,
 * every suffix read: the error fails the compile, and every declarator
 * keeps a type to parse on.
 */
static mcc_type_t *parse_array_dimensions(mcc_parser_t *p, mcc_type_t *element_type)
{
    size_t dims[PARSE_MAX_ARRAY_DIMS];
    bool dim_unsized[PARSE_MAX_ARRAY_DIMS];
    bool dim_is_vla[PARSE_MAX_ARRAY_DIMS];
    mcc_ast_node_t *dim_exprs[PARSE_MAX_ARRAY_DIMS];
    int num_dims = 0;
    bool outermost = p->parameter_array;
    p->parameter_array = false;

    while (parse_match(p, TOK_LBRACKET)) {
        mcc_location_t bracket = p->current->location;
        bool qualified = false;
        while (parse_match(p, TOK_STATIC) || parse_match(p, TOK_CONST) ||
               parse_match(p, TOK_VOLATILE) || parse_match(p, TOK_RESTRICT))
            qualified = true;
        if (qualified && !(outermost && num_dims == 0))
            mcc_error_at(p->ctx, bracket, "'static' or a type qualifier in array brackets other than a parameter's outermost");

        size_t dim = 0;
        bool is_vla = false;
        bool unsized = parse_check(p, TOK_RBRACKET);
        mcc_ast_node_t *length_expr = NULL;
        if (parse_check(p, TOK_STAR)) {
            parse_advance(p);
            is_vla = true;
        } else if (!parse_check(p, TOK_RBRACKET)) {
            mcc_ast_node_t *size_expr = parse_constant_expr(p);
            int64_t bound;
            if (size_expr && parse_eval_int_constant(p, size_expr, &bound)) {
                if (bound < 0) {
                    mcc_error_at(p->ctx, size_expr->location, "array size is negative");
                    bound = 0;
                } else if (bound == 0 && !parse_has_zero_array(p)) {
                    mcc_error_at(p->ctx, size_expr->location, "zero-length arrays are a GNU extension");
                }
                dim = (size_t)bound;
            } else if (size_expr) {
                /* Non-constant bound: a VLA whose count the codegen
                 * evaluates at run time. */
                is_vla = true;
                length_expr = size_expr;
            }
        }
        if (is_vla && !parse_has_vla(p))
            mcc_warning_at(p->ctx, p->peek->location, "variable length arrays are a C99 extension");
        parse_expect(p, TOK_RBRACKET, "]");

        if (num_dims >= PARSE_MAX_ARRAY_DIMS) {
            if (num_dims++ == PARSE_MAX_ARRAY_DIMS)
                mcc_error_at(p->ctx, p->peek->location, "array declarator exceeds %d dimensions", PARSE_MAX_ARRAY_DIMS);
            continue;
        }
        dims[num_dims] = dim;
        dim_unsized[num_dims] = unsized;
        dim_is_vla[num_dims] = is_vla;
        dim_exprs[num_dims] = length_expr;
        num_dims++;
    }

    if (num_dims > PARSE_MAX_ARRAY_DIMS)
        return element_type;
    mcc_type_t *type = element_type;
    for (int i = num_dims - 1; i >= 0 && type; i--) {
        mcc_type_t *arr = parse_array_derivation(p, type, dims[i], dim_unsized[i], dim_is_vla[i], dim_exprs[i]);
        if (!arr)
            return type;
        type = arr;
    }
    return type;
}

/* One parameter: its declarator (named or abstract) with the C parameter
 * adjustments, array of T -> pointer to T and function -> pointer to
 * function (C11 6.7.6.3p7-8).  The adjusted pointer keeps the inner array
 * types, VLA bounds included. */
static mcc_func_param_t *parse_parameter(mcc_parser_t *p, mcc_type_t *base_type)
{
    bool parameter_array = p->parameter_array;
    p->parameter_array = true;
    parse_declarator_result_t declarator = parse_declarator(p, base_type, true);
    p->parameter_array = parameter_array;
    mcc_type_t *type = declarator.type;
    if (!type)
        return NULL;
    if (type->kind == TYPE_ARRAY)
        type = parse_pointer_type(p, type->data.array.element);
    else if (type->kind == TYPE_FUNCTION)
        type = parse_pointer_type(p, type);
    if (!type)
        return NULL;

    mcc_func_param_t *param = mcc_alloc(p->ctx, sizeof(mcc_func_param_t));
    if (!param)
        return NULL;
    param->name = declarator.name;
    param->type = type;
    param->next = NULL;
    return param;
}

/* A function returns neither an array nor a function (C11 6.7.6.3p1). */
static void parse_check_return_type(mcc_parser_t *p, mcc_type_t *return_type)
{
    mcc_type_t *type = mcc_type_through_typedefs(return_type);
    if (type && (type->kind == TYPE_ARRAY || type->kind == TYPE_FUNCTION))
        mcc_error_at(p->ctx, p->current->location, "a function cannot return %s", type->kind == TYPE_ARRAY ? "an array" : "a function");
}

/* Parse function parameter list for abstract declarator */
static mcc_type_t *parse_function_suffix(mcc_parser_t *p, mcc_type_t *return_type)
{
    mcc_func_param_t *params = NULL;
    mcc_func_param_t *param_tail = NULL;
    int num_params = 0;
    bool is_variadic = false;
    /* Before C23, `()` declares a function without a prototype. */
    bool unprototyped = parse_check(p, TOK_RPAREN) && !parse_has_feature(p, MCC_FEAT_EMPTY_PARAMS_VOID);
    /* A function is the outermost derivation: no array brackets after it are. */
    p->parameter_array = false;

    if (!parse_check(p, TOK_RPAREN)) {
        /* Check for (void) - no parameters */
        if (parse_check(p, TOK_VOID)) {
            mcc_token_t *void_tok = p->peek;
            parse_advance(p);
            if (parse_check(p, TOK_RPAREN)) {
                /* (void) means no parameters */
                goto end_params;
            }
            /* void *p and the like */
            mcc_type_t *void_type = mcc_alloc(p->ctx, sizeof(mcc_type_t));
            if (!void_type) return NULL;
            void_type->kind = TYPE_VOID;
            mcc_func_param_t *param = parse_parameter(p, void_type);
            if (!param) return NULL;
            params = param;
            param_tail = param;
            num_params++;
            
            if (!parse_match(p, TOK_COMMA)) {
                goto end_params;
            }
            (void)void_tok;
        }
        
        do {
            /* Check for ellipsis */
            if (parse_match(p, TOK_ELLIPSIS)) {
                is_variadic = true;
                break;
            }
            
            /* C23: Skip attributes [[...]] on parameters */
            while (parse_check(p, TOK_LBRACKET2)) {
                if (!parse_has_feature(p, MCC_FEAT_ATTR_SYNTAX)) {
                    mcc_error_at(p->ctx, p->peek->location,
                        "C23 parameter attributes are not implemented by MCC");
                }
                parse_skip_attribute_specifier(p);
            }
            
            /* Parse parameter type */
            mcc_type_t *param_base = parse_declaration_specifiers(p);
            if (param_base)
                reject_declaration_specifiers(p, true);
            
            mcc_func_param_t *param = parse_parameter(p, param_base);
            if (!param) return NULL;
            /* Later parameters' bounds see it (prototype scope, left
             * below). */
            parse_hide_enumerator(p, param->name, p->typedef_depth + 1);
            
            if (!params) params = param;
            if (param_tail) param_tail->next = param;
            param_tail = param;
            num_params++;
            if (num_params > PARSE_MAX_PARAMS) {
                mcc_error_at(p->ctx, p->peek->location,
                             "function exceeds %d parameters",
                             PARSE_MAX_PARAMS);
                return NULL;
            }
            
        } while (parse_match(p, TOK_COMMA) && !parse_check(p, TOK_ELLIPSIS));
        
        /* Check for trailing ellipsis */
        if (parse_match(p, TOK_ELLIPSIS)) {
            is_variadic = true;
        }
    }
    
end_params:
    parse_expect(p, TOK_RPAREN, ")");
    parse_check_return_type(p, return_type);
    /* The parameters' scope ends with the list. */
    for (mcc_enum_entry_t **entry = &p->enumerators; *entry;) {
        if ((*entry)->hidden && (*entry)->depth > p->typedef_depth)
            *entry = (*entry)->next;
        else
            entry = &(*entry)->next;
    }
    
    mcc_type_t *func = mcc_type_function(p->types, return_type, params, num_params, is_variadic);
    if (!func)
        return NULL;

    func->data.function.is_oldstyle = unprototyped;
    return func;
}

/*
 * Parse abstract-declarator:
 *   pointer
 *   pointer? direct-abstract-declarator
 * 
 * This handles complex types like:
 *   int *           -> pointer to int
 *   int **          -> pointer to pointer to int
 *   int (*)[10]     -> pointer to array of 10 ints
 *   int (*)(int)    -> pointer to function(int) returning int
 *   int *(*)[10]    -> pointer to array of 10 pointers to int
 */
/*
 * Parse a complete declarator (named or abstract)
 * 
 * This is the main entry point for parsing C declarators.
 * It handles the full complexity of C declarator syntax:
 *   int *p           -> pointer to int
 *   int a[10]        -> array of 10 ints
 *   int (*p)[10]     -> pointer to array of 10 ints
 *   int (*f)(int)    -> pointer to function(int) returning int
 *   int *(*arr)[5]   -> pointer to array of 5 pointers to int
 */

/* Forward declaration for recursive parsing */
static parse_declarator_result_t parse_direct_declarator(mcc_parser_t *p, mcc_type_t *base_type, bool allow_abstract);

/* The derivations `type` applies to `placeholder` (pointers, arrays and
 * functions, outermost first), applied to `base` instead: each one is made
 * again, so that an array takes its element's size and checks it.  After
 * an error an array derivation reported, the type built so far. */
static mcc_type_t *parse_rebuild_derivations(mcc_parser_t *p, mcc_type_t *type, mcc_type_t *placeholder, mcc_type_t *base)
{
    size_t depth = 0;
    for (mcc_type_t *curr = type; curr && curr != placeholder; curr = mcc_type_derived_from(curr))
        depth++;
    if (!depth)
        return base;
    mcc_type_t **chain = mcc_alloc_array(p->ctx, depth, sizeof(*chain));
    if (!chain)
        return NULL;
    size_t index = 0;
    for (mcc_type_t *curr = type; curr && curr != placeholder; curr = mcc_type_derived_from(curr))
        chain[index++] = curr;

    mcc_type_t *built = base;
    while (index-- > 0) {
        mcc_type_t *node = chain[index];
        mcc_type_t *copy;
        if (node->kind == TYPE_ARRAY) {
            copy = parse_array_derivation(p, built, node->data.array.length, node->data.array.is_unsized, node->data.array.is_vla,
                                          node->data.array.length_expr);
            if (!copy)
                return built;
            copy->qualifiers = node->qualifiers;
        } else {
            copy = mcc_alloc(p->ctx, sizeof(mcc_type_t));
            if (!copy)
                return NULL;
            *copy = *node;
            if (node->kind == TYPE_POINTER) {
                copy->data.pointer.pointee = built;
            } else {
                parse_check_return_type(p, built);
                copy->data.function.return_type = built;
            }
        }
        built = copy;
    }
    return built;
}

parse_declarator_result_t parse_declarator(mcc_parser_t *p, mcc_type_t *base_type, bool allow_abstract)
{
    /* Pointer prefixes bind looser than the direct declarator's suffixes:
     * they wrap the base type (the first '*' innermost), and the suffixes
     * then apply to that, so int *a[4] is an array of pointers.  C sets no
     * limit on their number (5.2.4.1 asks for at least 12). */
    mcc_type_t *type = base_type;
    while (parse_match(p, TOK_STAR)) {
        mcc_type_t *ptr = parse_pointer_type(p, type);
        if (!ptr) return (parse_declarator_result_t){ NULL, NULL };
        ptr->qualifiers = parse_pointer_qualifiers(p);
        type = ptr;
    }

    return parse_direct_declarator(p, type, allow_abstract);
}

/*
 * Parse direct-declarator:
 *   identifier
 *   ( declarator )
 *   direct-declarator [ constant-expression? ]
 *   direct-declarator ( parameter-type-list )
 */
static parse_declarator_result_t parse_direct_declarator(mcc_parser_t *p, mcc_type_t *base_type, bool allow_abstract)
{
    parse_declarator_result_t result = { base_type, NULL };
    
    /* Check for grouped declarator: ( declarator ) */
    if (parse_check(p, TOK_LPAREN)) {
        /* Need to distinguish between:
         * - Grouped declarator: (*p), (*arr)[10], (*f)(int)
         * - Function parameters: (int, int), (void)
         * 
         * It's a grouped declarator if after '(' we see:
         * - '*' (pointer)
         * - identifier followed by ')' or '[' or '('
         * - '(' (nested grouping)
         */
        parse_advance(p); /* consume '(' */
        
        bool is_grouped = false;
        if (parse_check(p, TOK_STAR) || parse_check(p, TOK_LBRACKET)) {
            is_grouped = true;
        } else if (parse_check(p, TOK_LPAREN)) {
            is_grouped = true;
        } else if (parse_check(p, TOK_IDENT)) {
            /* Could be grouped declarator with name, or function param */
            /* For now, treat identifier as grouped declarator name */
            is_grouped = true;
        } else if (parse_check(p, TOK_RPAREN) && allow_abstract) {
            /* Empty parens in abstract declarator - function type */
            is_grouped = false;
        }
        
        if (is_grouped) {
            /* The inner declarator's derivations apply to the type the
             * suffixes after ')' make of the base type, which is read only
             * afterwards: parse them on a placeholder, a complete object
             * type so that an array of it can be formed, then rebuild them
             * on that type. */
            mcc_type_t *placeholder = mcc_alloc(p->ctx, sizeof(mcc_type_t));
            if (!placeholder)
                return (parse_declarator_result_t){ NULL, NULL };
            placeholder->kind = TYPE_CHAR;
            placeholder->size = 1;
            placeholder->align = 1;

            /* The suffixes after ')' derive the outermost type only when the
             * parentheses hold no derivation of their own. */
            bool parameter_array = p->parameter_array;
            p->parameter_array = false;
            parse_declarator_result_t inner = parse_declarator(p, placeholder, allow_abstract);
            parse_expect(p, TOK_RPAREN, ")");
            p->parameter_array = parameter_array && inner.type == placeholder;

            mcc_type_t *outer_type = parse_array_dimensions(p, base_type);
            if (!outer_type)
                return (parse_declarator_result_t){ NULL, inner.name };
            if (parse_match(p, TOK_LPAREN))
                outer_type = parse_function_suffix(p, outer_type);
            if (!outer_type)
                return (parse_declarator_result_t){ NULL, inner.name };

            result.type = parse_rebuild_derivations(p, inner.type, placeholder, outer_type);
            result.name = inner.name;
            return result;
        } else {
            /* Function parameters */
            result.type = parse_function_suffix(p, base_type);
            return result;
        }
    }
    
    /* Parse identifier (if present and not abstract) */
    if (parse_check(p, TOK_IDENT)) {
        result.name = mcc_strdup(p->ctx, p->peek->text);
        parse_advance(p);
    } else if (!allow_abstract) {
        mcc_error_at(p->ctx, p->peek->location, "expected identifier");
    }
    
    /* Function suffixes, then the array dimensions (built inside out). */
    while (parse_match(p, TOK_LPAREN))
        result.type = parse_function_suffix(p, result.type);
    result.type = parse_array_dimensions(p, result.type);
    return result;
}

/* Wrapper for backward compatibility */
mcc_type_t *parse_abstract_declarator(mcc_parser_t *p, mcc_type_t *base_type)
{
    parse_declarator_result_t result = parse_declarator(p, base_type, true);
    return result.type;
}
