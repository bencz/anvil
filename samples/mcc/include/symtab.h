/*
 * MCC - Micro C Compiler
 * Symbol Table
 */

#ifndef MCC_SYMTAB_H
#define MCC_SYMTAB_H

/* Symbol kinds */
typedef enum {
    SYM_VAR,            /* Variable */
    SYM_FUNC,           /* Function */
    SYM_PARAM,          /* Function parameter */
    SYM_TYPEDEF,        /* Typedef name */
    SYM_STRUCT,         /* Struct tag */
    SYM_UNION,          /* Union tag */
    SYM_ENUM,           /* Enum tag */
    SYM_ENUM_CONST,     /* Enum constant */
    SYM_LABEL,          /* Label (goto target) */
    
    SYM_COUNT
} mcc_sym_kind_t;

/* Forward declarations */
typedef struct mcc_symbol mcc_symbol_t;
typedef struct mcc_scope mcc_scope_t;
typedef struct mcc_symtab mcc_symtab_t;

/* Symbol structure */
struct mcc_symbol {
    mcc_sym_kind_t kind;
    const char *name;
    mcc_type_t *type;
    mcc_location_t location;    /* Where symbol was declared */
    
    /* Storage info */
    mcc_storage_class_t storage;

    /* Assembly symbol of a file-scope object or function (NULL otherwise).
     * Internal-linkage symbols of a closed translation unit get a name
     * unique within the combined output. */
    const char *link_name;

    /* A block-scope declaration of a function or an `extern` object: the
     * declaration of the entity it names (C11 6.2.2p4), NULL when there was
     * none to link to. */
    mcc_symbol_t *entity;

    /* The last translation unit that declared it (the count of units
     * closed before it). */
    unsigned unit;
    
    /* For variables: stack offset or global name */
    union {
        int stack_offset;       /* Local variable offset */
        const char *global_name; /* Global variable/function name */
        int enum_value;         /* Enum constant value */
    } data;
    
    /* A file-scope object's _Alignas over its declarations (0: none) and the
     * declaration that defines it: the initialized one, else the last
     * tentative one (C11 6.7.5p7). */
    size_t alignment;
    struct mcc_ast_node *definition;
    bool definition_initialized;

    /* Flags */
    bool is_defined;            /* Has definition (vs just declaration) */
    bool is_noreturn;           /* Function declared _Noreturn */
    bool is_cold;               /* Function declared __attribute__((cold)) */
    bool is_pure;               /* Function declared __attribute__((pure)) */
    bool is_const_call;         /* Function declared __attribute__((const)) */
    bool is_used;               /* Has been referenced */
    bool is_parameter;          /* Is function parameter */
    
    /* AST node (for functions with bodies) */
    mcc_ast_node_t *ast_node;
    
    /* Hash chain */
    mcc_symbol_t *next;
};

/* Scope structure */
struct mcc_scope {
    mcc_scope_t *parent;        /* Enclosing scope */
    
    /* Symbol hash table */
    mcc_symbol_t **symbols;
    size_t table_size;
    size_t num_symbols;
    
    /* Tag namespace (struct/union/enum) */
    mcc_symbol_t **tags;
    size_t tag_table_size;
    size_t num_tags;
    
    /* Label namespace (function scope only) */
    mcc_symbol_t **labels;
    size_t label_table_size;
    size_t num_labels;
    
    /* Scope info */
    int depth;                  /* Nesting depth */
    bool is_file_scope;         /* Global scope */
    bool is_function_scope;     /* Function body scope */
    bool is_block_scope;        /* Block scope */
    
    /* For local variables: current stack offset */
    int stack_offset;
};

/* Symbol table structure */
struct mcc_symtab {
    mcc_context_t *ctx;
    mcc_scope_t *current;       /* Current scope */
    mcc_scope_t *global;        /* Global/file scope */

    /* The translation unit being analyzed, and the earlier units' symbols
     * its internal-linkage declarations hide until it closes. */
    unsigned unit;
    mcc_symbol_t *hidden;

    /* Every unit's block-scope declarations with linkage, in order: the
     * unit's later declarations of their names link to them and must agree
     * with them, and an external one names the entity of every unit. */
    mcc_symbol_t **block_linked;
    size_t block_linked_count;
    size_t block_linked_capacity;
    
    /* Type context */
    mcc_type_context_t *types;
};

/* Symbol table lifecycle */
mcc_symtab_t *mcc_symtab_create(mcc_context_t *ctx, mcc_type_context_t *types);
void mcc_symtab_destroy(mcc_symtab_t *symtab);

/* Scope management */
void mcc_symtab_push_scope(mcc_symtab_t *symtab);
void mcc_symtab_push_function_scope(mcc_symtab_t *symtab);
void mcc_symtab_pop_scope(mcc_symtab_t *symtab);
mcc_scope_t *mcc_symtab_current_scope(mcc_symtab_t *symtab);
bool mcc_symtab_is_global_scope(mcc_symtab_t *symtab);

/* Symbol operations */
mcc_symbol_t *mcc_symtab_define(mcc_symtab_t *symtab, const char *name,
                                 mcc_sym_kind_t kind, mcc_type_t *type,
                                 mcc_location_t loc);
mcc_symbol_t *mcc_symtab_lookup(mcc_symtab_t *symtab, const char *name);

/* The earlier declaration of `kind` a block-scope declaration of `name`
 * with linkage links to (C11 6.2.2p4): the visible one when it has linkage
 * (a function, a file-scope object or a linked block-scope one), else the
 * file-scope one, else an earlier block-scope one of the unit (in another
 * block); NULL when there is none.  Call it before defining the new
 * declaration. */
mcc_symbol_t *mcc_symtab_linked_declaration(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind);

/* Records `sym`, a block-scope object declaration with linkage (the
 * block-scope functions are recorded by mcc_symtab_define); false when it
 * cannot be recorded. */
bool mcc_symtab_record_block_linkage(mcc_symtab_t *symtab, mcc_symbol_t *sym);

/* The first block-scope declaration of `name` and `kind` of the unit that
 * a file-scope declaration of it, declared after it, must agree with (C11
 * 6.2.7p2); NULL when there is none. */
mcc_symbol_t *mcc_symtab_block_declaration(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind);

/* The declaration of the entity `sym` names: its `entity` (a block-scope
 * declaration with linkage, linked to an earlier one), else `sym`. */
mcc_symbol_t *mcc_symbol_entity(const mcc_symbol_t *sym);
/* Whether the declaration with linkage `sym` has internal linkage: the
 * entity it names is declared static (C11 6.2.2p3, p4); false for NULL. */
bool mcc_symbol_links_internally(const mcc_symbol_t *sym);

/* A block-scope declaration of `name` and `kind` of the unit with external
 * linkage (it links to no internal declaration), which a later file-scope
 * `static` declaration of the name contradicts (C11 6.2.2p7); NULL when
 * there is none. */
mcc_symbol_t *mcc_symtab_block_external(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind);

/* The earlier declaration with linkage that a declaration of `name` and
 * `kind` with linkage (`external`: external linkage) would name though it
 * declares the other kind, an object for a function or a function for an
 * object (C11 6.2.2, 6.2.7p2): a file-scope one, a block-scope one of the
 * unit or, for an external declaration, an earlier unit's block-scope one
 * with external linkage; NULL when there is none.  Call it before defining
 * the new declaration. */
mcc_symbol_t *mcc_symtab_kind_conflict(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind, bool external);

/* Ends translation unit `unit` of a multi-file compilation: its
 * internal-linkage objects and functions leave the shared file scope and
 * receive the unique link name "<name>.<unit>". */
void mcc_symtab_close_unit(mcc_symtab_t *symtab, unsigned unit);

/* Before a file-scope `static` declaration of `name`: an earlier unit's
 * file-scope declaration of it has external linkage and names another
 * entity (C11 6.2.2p2), so it leaves name lookup until this unit closes. */
void mcc_symtab_hide_earlier_unit(mcc_symtab_t *symtab, const char *name);
mcc_symbol_t *mcc_symtab_lookup_current(mcc_symtab_t *symtab, const char *name);

/* Tag namespace operations */
mcc_symbol_t *mcc_symtab_define_tag(mcc_symtab_t *symtab, const char *name,
                                     mcc_sym_kind_t kind, mcc_type_t *type,
                                     mcc_location_t loc);
mcc_symbol_t *mcc_symtab_lookup_tag(mcc_symtab_t *symtab, const char *name);
mcc_symbol_t *mcc_symtab_lookup_tag_current(mcc_symtab_t *symtab, const char *name);

/* Label operations (function scope) */
mcc_symbol_t *mcc_symtab_define_label(mcc_symtab_t *symtab, const char *name,
                                       mcc_location_t loc);
mcc_symbol_t *mcc_symtab_lookup_label(mcc_symtab_t *symtab, const char *name);

/* Typedef check (for parser) */
bool mcc_symtab_is_typedef(mcc_symtab_t *symtab, const char *name);

/* Utilities */
const char *mcc_sym_kind_name(mcc_sym_kind_t kind);

#endif /* MCC_SYMTAB_H */
