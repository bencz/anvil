/*
 * MCC - Micro C Compiler
 * Parser Internal Header
 * 
 * This file contains internal structures, constants, and function
 * declarations used by the parser implementation.
 */

#ifndef MCC_PARSE_INTERNAL_H
#define MCC_PARSE_INTERNAL_H

#include "mcc.h"

static inline void *parse_grow_array(mcc_parser_t *p, void *array,
                                     size_t used, size_t *capacity,
                                     size_t element_size, size_t initial)
{
    if (!p || !capacity || !element_size || !initial ||
        *capacity > SIZE_MAX / 2) {
        if (p) mcc_fatal(p->ctx, "parser table capacity overflow");
        return NULL;
    }
    size_t next = *capacity ? *capacity * 2 : initial;
    void *grown = mcc_realloc_array(p->ctx, array, used, next, element_size);
    if (!grown) return NULL;
    *capacity = next;
    return grown;
}

/* ============================================================
 * Constants
 * ============================================================ */

#define PARSE_MAX_PARAMS    256
#define PARSE_MAX_FIELDS    1024
#define PARSE_MAX_ARGS      256
#define PARSE_MAX_ARRAY_DIMS 32

/* ============================================================
 * Token Operations (parser.c)
 * ============================================================ */

mcc_token_t *parse_advance(mcc_parser_t *p);
bool parse_check(mcc_parser_t *p, mcc_token_type_t type);
void parse_fenv_access(mcc_parser_t *p);
bool parse_match(mcc_parser_t *p, mcc_token_type_t type);
mcc_token_t *parse_expect(mcc_parser_t *p, mcc_token_type_t type, const char *msg);
/* GNU attributes, `__attribute__` next: ((cold)) and ((noreturn)) (also
 * spelled with surrounding underscores) mark the function `specs`
 * declares; MCC refuses any other. */
void parse_gnu_attributes(mcc_parser_t *p, mcc_decl_specs_t *specs);
void parse_synchronize(mcc_parser_t *p);
void parse_skip_unconsumed(mcc_parser_t *p, const mcc_token_t *start);
void parse_close_list(mcc_parser_t *p, int errors);
/* Skips one attribute specifier [[ ... ]] (at TOK_LBRACKET2), its
 * brackets balanced. */
void parse_skip_attribute_specifier(mcc_parser_t *p);

/* ============================================================
 * Type Parsing (parse_type.c)
 * ============================================================ */

/* Check if current token starts a type */
bool parse_is_type_start(mcc_parser_t *p);
/* A type name in an expression (cast, sizeof, _Alignof): also a declaration
 * specifier, diagnosed there. */
bool parse_is_type_name_start(mcc_parser_t *p);

/* Check if current token starts a declaration */
bool parse_is_declaration_start(mcc_parser_t *p);

/* Check if identifier is a typedef name */
bool parse_is_typedef_name(mcc_parser_t *p, const char *name);

/* Block-scope tracking for typedefs: enter increases depth, leave
 * pops every typedef entry registered at the current depth. This is
 * what lets `void f() { typedef int T; }` not leak `T` into callers. */
static inline void parse_typedef_scope_enter(mcc_parser_t *p)
{
    p->typedef_depth++;
}

static inline void parse_typedef_scope_leave(mcc_parser_t *p)
{
    while (p->typedefs && p->typedefs->depth >= p->typedef_depth) {
        p->typedefs = p->typedefs->next;
    }
    while (p->enumerators && p->enumerators->depth >= p->typedef_depth) {
        p->enumerators = p->enumerators->next;
    }
    while (p->enum_types && p->enum_types->depth >= p->typedef_depth) {
        p->enum_types = p->enum_types->next;
    }
    if (p->typedef_depth > 0) p->typedef_depth--;
}

/* The value of enumerator `name` in the scope in effect: false when there
 * is none, or an ordinary identifier declared since hides it. */
bool parse_lookup_enumerator(mcc_parser_t *p, const char *name, int64_t *value);
/* Ordinary identifier `name`, declared at `depth`, hides the enumerator
 * of its name there; its scope begins after its declarator. */
void parse_hide_enumerator(mcc_parser_t *p, const char *name, int depth);

/* Evaluates an integer constant expression (C11 6.6p6) at parse time:
 * literals, enumerators seen so far, sizeof/_Alignof of a type, casts to
 * integer types and the arithmetic, bitwise, relational, logical and
 * conditional operators.  Returns false when `expr` is not one. */
bool parse_eval_int_constant(mcc_parser_t *p, mcc_ast_node_t *expr,
                             int64_t *value);

/* Declaration specifiers alone (type, qualifiers, inline, noreturn): the
 * base type a declaration's declarators each start from. */
mcc_type_t *parse_declaration_specifiers(mcc_parser_t *p);
/* Declaration specifiers followed by pointer stars and their qualifiers
 * (a type name's leading pointers). */
mcc_type_t *parse_type_specifier(mcc_parser_t *p);

/* Parse abstract declarator (for casts and sizeof) */
mcc_type_t *parse_abstract_declarator(mcc_parser_t *p, mcc_type_t *base_type);

/* ============================================================
 * Expression Parsing (parse_expr.c)
 * ============================================================ */

/* Parse primary expression (literals, identifiers, parenthesized) */
mcc_ast_node_t *parse_primary(mcc_parser_t *p);

/* Parse postfix expression ([], (), ., ->, ++, --) */
mcc_ast_node_t *parse_postfix(mcc_parser_t *p);

/* Parse unary expression (++, --, &, *, +, -, ~, !) */
mcc_ast_node_t *parse_unary(mcc_parser_t *p);

/* Parse binary expression with precedence climbing */
mcc_ast_node_t *parse_binary(mcc_parser_t *p, int min_prec);

/* Parse ternary expression (?:) */
mcc_ast_node_t *parse_ternary(mcc_parser_t *p);

/* Parse assignment expression */
mcc_ast_node_t *parse_assignment_expr(mcc_parser_t *p);

/* Parse comma expression */
mcc_ast_node_t *parse_expression(mcc_parser_t *p);

/* Parse constant expression (for array sizes, case labels, etc.) */
mcc_ast_node_t *parse_constant_expr(mcc_parser_t *p);
/* `_Static_assert ( constant-expression , string-literal ) ;` from the
 * keyword on: the expression, and the message (NULL when C23 omits it). */
mcc_ast_node_t *parse_static_assert(mcc_parser_t *p, const char **message);

/* ============================================================
 * Statement Parsing (parse_stmt.c)
 * ============================================================ */

/* Parse compound statement { ... } */
mcc_ast_node_t *parse_compound_stmt(mcc_parser_t *p);

/* Parse any statement */
mcc_ast_node_t *parse_statement(mcc_parser_t *p);

/* Parse if statement */
mcc_ast_node_t *parse_if_stmt(mcc_parser_t *p);

/* Parse while statement */
mcc_ast_node_t *parse_while_stmt(mcc_parser_t *p);

/* Parse do-while statement */
mcc_ast_node_t *parse_do_stmt(mcc_parser_t *p);

/* Parse for statement */
mcc_ast_node_t *parse_for_stmt(mcc_parser_t *p);

/* Parse switch statement */
mcc_ast_node_t *parse_switch_stmt(mcc_parser_t *p);

/* Parse return statement */
mcc_ast_node_t *parse_return_stmt(mcc_parser_t *p);

/* Parse goto statement */
mcc_ast_node_t *parse_goto_stmt(mcc_parser_t *p);

/* Parse labeled statement (label:, case:, default:) */
mcc_ast_node_t *parse_labeled_stmt(mcc_parser_t *p);

/* ============================================================
 * Declaration Parsing (parse_decl.c)
 * ============================================================ */

/* Parse any declaration (variable, function, typedef, struct, etc.) */
mcc_ast_node_t *parse_declaration(mcc_parser_t *p);


/* Parse struct/union definition */
mcc_type_t *parse_struct_or_union(mcc_parser_t *p, bool is_union);

/* Parse enum definition */
mcc_type_t *parse_enum(mcc_parser_t *p);

/* Parse initializer (expression or { ... }) */
mcc_ast_node_t *parse_initializer(mcc_parser_t *p);

/* ============================================================
 * Declarator Parsing (parse_type.c)
 * 
 * C declarators are "inside-out":
 *   int *p         -> pointer to int
 *   int a[10]      -> array of 10 ints  
 *   int (*p)[10]   -> pointer to array of 10 ints
 *   int (*f)(int)  -> pointer to function returning int
 * ============================================================ */

/* Result of parsing a declarator */
typedef struct {
    mcc_type_t *type;       /* Complete type including declarator */
    const char *name;       /* Identifier name (NULL for abstract) */
} parse_declarator_result_t;

/* Parse a declarator (named or abstract) */
parse_declarator_result_t parse_declarator(mcc_parser_t *p, mcc_type_t *base_type, bool allow_abstract);

/* ============================================================
 * C Standard Feature Checks for Parser
 * ============================================================ */

/* Check if a parser feature is enabled */
static inline bool parse_has_feature(mcc_parser_t *p, mcc_feature_id_t feat)
{
    return mcc_ctx_has_feature(p->ctx, feat);
}

/* C99: Mixed declarations and statements */
static inline bool parse_has_mixed_decl(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_MIXED_DECL);
}

/* C99: Declarations in for loop init */
static inline bool parse_has_for_decl(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_FOR_DECL);
}

/* C99: Variable Length Arrays */
static inline bool parse_has_vla(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_VLA);
}

/* C99: Designated initializers */
static inline bool parse_has_designated_init(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_DESIGNATED_INIT);
}

/* C99: Compound literals */
static inline bool parse_has_compound_lit(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_COMPOUND_LIT);
}

/* C99: Flexible array members */
static inline bool parse_has_flexible_array(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_FLEXIBLE_ARRAY);
}

/* C99: inline functions */
static inline bool parse_has_inline(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_INLINE);
}

/* C99: restrict qualifier */
static inline bool parse_has_restrict(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_RESTRICT);
}

/* C99: _Bool type */
static inline bool parse_has_bool(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_BOOL);
}

/* C99: long long type */
static inline bool parse_has_long_long(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_LONG_LONG);
}

/* C11: _Alignas specifier */
static inline bool parse_has_alignas(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_ALIGNAS);
}

/* C11: _Alignof operator */
static inline bool parse_has_alignof(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_ALIGNOF);
}

/* C11: _Static_assert */
static inline bool parse_has_static_assert(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_STATIC_ASSERT);
}

/* C11: _Generic selection */
static inline bool parse_has_generic(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_GENERIC);
}

/* C11: _Noreturn function specifier */
static inline bool parse_has_noreturn(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_NORETURN);
}

/* C11: _Atomic type qualifier */
static inline bool parse_has_atomic(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_ATOMIC);
}

/* C11: _Thread_local storage class */
static inline bool parse_has_thread_local(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_THREAD_LOCAL);
}

/* C11: Anonymous structs/unions */
static inline bool parse_has_anonymous_struct(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_ANONYMOUS_STRUCT);
}

/* C23: nullptr constant */
static inline bool parse_has_nullptr(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_NULLPTR);
}

/* C23: constexpr specifier */
static inline bool parse_has_constexpr(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_CONSTEXPR);
}

/* C23: typeof operator */
static inline bool parse_has_typeof(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_TYPEOF);
}

/* C23: auto type inference */
static inline bool parse_has_auto_type(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_AUTO_TYPE);
}

/* C23: bool keyword (not _Bool) */
static inline bool parse_has_bool_keyword(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_BOOL_KEYWORD);
}

/* C23: true/false keywords */
static inline bool parse_has_true_false(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_TRUE_FALSE);
}

/* GNU: Statement expressions ({ ... }) */
static inline bool parse_has_stmt_expr(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_GNU_STMT_EXPR);
}

/* GNU: Labels as values (&&label) */
static inline bool parse_has_label_addr(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_GNU_LABEL_ADDR);
}

/* GNU: Zero-length arrays (int a[0]) */
static inline bool parse_has_zero_array(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_GNU_ZERO_ARRAY);
}

/* GNU: Case ranges (case 1 ... 5:) */
static inline bool parse_has_case_range(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_GNU_CASE_RANGE);
}

/* GNU: __typeof__ */
static inline bool parse_has_gnu_typeof(mcc_parser_t *p)
{
    return parse_has_feature(p, MCC_FEAT_GNU_TYPEOF);
}

/* ============================================================
 * Helper Macros for Feature Warnings
 * ============================================================ */

/* Warn if using a feature not available in current standard */
#define PARSE_WARN_FEATURE(p, feat, loc, msg) \
    do { \
        if (!parse_has_feature(p, feat)) { \
            mcc_warning_at((p)->ctx, loc, msg " is a C99 extension"); \
        } \
    } while (0)

/* Error if using a feature not available in current standard */
#define PARSE_REQUIRE_FEATURE(p, feat, loc, msg) \
    do { \
        if (!parse_has_feature(p, feat)) { \
            mcc_error_at((p)->ctx, loc, msg " requires C99 or later"); \
            return NULL; \
        } \
    } while (0)

#endif /* MCC_PARSE_INTERNAL_H */
