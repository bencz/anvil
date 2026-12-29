/*
 * MCC - Micro C Compiler
 * Parser interface
 */

#ifndef MCC_PARSER_H
#define MCC_PARSER_H

#include "types.h"

/* Forward declarations */
typedef struct mcc_parser mcc_parser_t;
struct mcc_type;
struct mcc_type_context;

/* Struct/union type entry */
typedef struct mcc_struct_entry {
    const char *tag;
    struct mcc_type *type;
    struct mcc_struct_entry *next;
} mcc_struct_entry_t;

/* Typedef entry: a linked-list LIFO with a depth so we can pop entries
 * registered inside a block when the block closes. */
typedef struct mcc_typedef_entry {
    const char *name;
    struct mcc_type *type;
    int depth;                  /* 0 = file scope, >0 = nested block scope */
    struct mcc_typedef_entry *next;
} mcc_typedef_entry_t;

/* Enumerator visible to parse-time integer constant expressions (array
 * bounds and later enumerators), scoped like typedef names; `hidden`: an
 * ordinary identifier of that name declared at `depth` hides the
 * enumerators of outer scopes there (C11 6.2.1p4). */
typedef struct mcc_enum_entry {
    const char *name;
    int64_t value;
    int depth;
    bool hidden;
    struct mcc_enum_entry *next;
} mcc_enum_entry_t;

/* Parser state */
/* What declaration specifiers say besides the type (C11 6.7): the storage
 * class, the function specifiers and the alignment, from the last
 * parse_declaration_specifiers call, for the construct it began. */
typedef struct {
    mcc_storage_class_t storage;
    bool is_thread_local;
    bool is_inline;
    bool is_noreturn;               /* _Noreturn or __attribute__((noreturn)) */
    bool is_cold;                   /* __attribute__((cold)) */
    bool is_pure;                   /* __attribute__((pure)) */
    bool is_const_call;             /* __attribute__((const)) */
    size_t alignment;               /* the strictest _Alignas (0: none) */
    mcc_location_t location;        /* where the first of them stands */
} mcc_decl_specs_t;

/* The first function specifier or function attribute `specs` holds, as a
 * diagnostic names it; NULL when it holds none. */
const char *mcc_function_specifier_name(const mcc_decl_specs_t *specs);

struct mcc_parser {
    mcc_context_t *ctx;
    mcc_preprocessor_t *pp;     /* Token source */
    struct mcc_type_context *types; /* Target-aware parse-time layout */
    /* The translation unit parsed, counted from 0 in the compilation: the
     * unit of the record types it declares (mcc_type_t.data.record.unit). */
    unsigned unit;

    /* Current and lookahead tokens */
    mcc_token_t *current;
    mcc_token_t *peek;

    /* Scope tracking for typedef names */
    struct mcc_symtab *symtab;

    /* Struct/union type table */
    mcc_struct_entry_t *struct_types;
    /* Enumerated types by tag (LIFO, head is innermost), popped with
     * typedef scopes: a reference is the type its definition made, whose
     * enumerators decide a bit-field's signedness. */
    struct mcc_enum_tag {
        const char *tag;
        struct mcc_type *type;
        int depth;
        struct mcc_enum_tag *next;
    } *enum_types;

    /* Typedef table (LIFO, head is innermost) + current block depth. */
    mcc_typedef_entry_t *typedefs;
    int typedef_depth;

    /* Enumerators (LIFO, head is innermost), popped with typedef scopes. */
    mcc_enum_entry_t *enumerators;

    /* The last declaration specifiers' storage class, function specifiers
     * and alignment. */
    mcc_decl_specs_t specs;

    /* #pragma pack: the cap on member alignment in effect (0: none) and
     * the caps pack(push) saved, each with its label (NULL: none). */
    size_t pack;
    struct mcc_pack_entry {
        size_t value;
        const char *name;
    } *pack_stack;
    size_t pack_depth, pack_capacity;

    /* The next array brackets are a parameter's outermost derivation, the
     * only ones that may hold `static` or qualifiers (C11 6.7.6.2p1). */
    bool parameter_array;

    /* #pragma STDC FENV_ACCESS in force, and whether the function being
     * parsed reads the FP environment anywhere in its body. */
    bool fenv_access;
    bool fenv_function;

    /* Error recovery: the blocks and record bodies open around the
     * parser, whose loops read a '}' synchronization stops before. */
    bool panic_mode;
    int sync_depth;
};

/* Parser lifecycle */
mcc_parser_t *mcc_parser_create(mcc_context_t *ctx, mcc_preprocessor_t *pp);
void mcc_parser_destroy(mcc_parser_t *parser);

/* Main parsing entry point */
mcc_ast_node_t *mcc_parser_parse(mcc_parser_t *parser);

/* Parse specific constructs (for testing) */
mcc_ast_node_t *mcc_parser_parse_expression(mcc_parser_t *parser);
mcc_ast_node_t *mcc_parser_parse_statement(mcc_parser_t *parser);
mcc_ast_node_t *mcc_parser_parse_declaration(mcc_parser_t *parser);

/* Token operations */
mcc_token_t *mcc_parser_advance(mcc_parser_t *parser);
bool mcc_parser_check(mcc_parser_t *parser, mcc_token_type_t type);
bool mcc_parser_match(mcc_parser_t *parser, mcc_token_type_t type);
mcc_token_t *mcc_parser_expect(mcc_parser_t *parser, mcc_token_type_t type, const char *msg);

/* Error recovery */
void mcc_parser_synchronize(mcc_parser_t *parser);

#endif /* MCC_PARSER_H */
