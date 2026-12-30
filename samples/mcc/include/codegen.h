/*
 * MCC - Micro C Compiler
 * Code Generator (ANVIL backend)
 */

#ifndef MCC_CODEGEN_H
#define MCC_CODEGEN_H

#include <anvil/anvil.h>

/* Forward declaration */
typedef struct mcc_codegen mcc_codegen_t;

/* The scalar debug types (codegen_debug.c's scalar_form): the character,
 * integer, _Bool, floating and complex types by name. */
enum { CODEGEN_DEBUG_SCALAR_FORMS = 18 };
/* The alias classes of scalar objects: integers by size (a signed type
 * and its unsigned one, an enumeration and its integer, are one class),
 * floating types by size, _Bool, pointers.  Character types, aggregates
 * and complex types take none: they may alias anything. */
typedef enum {
    MCC_ALIAS_BOOL,
    MCC_ALIAS_INT2,
    MCC_ALIAS_INT4,
    MCC_ALIAS_INT8,
    MCC_ALIAS_FLOAT4,
    MCC_ALIAS_FLOAT8,
    MCC_ALIAS_FLOAT_WIDE,
    MCC_ALIAS_POINTER,
    MCC_ALIAS_CLASS_COUNT
} mcc_alias_class_t;

/* Code generator state */
struct mcc_codegen {
    mcc_context_t *mcc_ctx;
    mcc_symtab_t *symtab;
    mcc_type_context_t *types;
    
    /* ANVIL context and module */
    anvil_ctx_t *anvil_ctx;
    anvil_module_t *anvil_mod;
    
    /* Current function being generated */
    anvil_func_t *current_func;
    anvil_block_t *current_block;
    const char *current_func_name;  /* For __func__ (C99) */
    mcc_type_t *current_return_type;
    anvil_value_t *current_result_pointer;
    
    /* For break/continue, and how many of vla_saves their targets keep */
    anvil_block_t *break_target;
    anvil_block_t *continue_target;
    size_t break_vla_depth;
    size_t continue_vla_depth;
    
    /* Innermost switch being generated.  case/default labels may appear at
     * any depth of its body and resolve to these blocks; the merge block is
     * created by the first edge that reaches it, so it is never orphaned. */
    struct mcc_switch_info {
        mcc_ast_node_t **cases;
        anvil_block_t **blocks;
        size_t num_cases;
        anvil_block_t *default_block;
        anvil_block_t *end_block;
        size_t vla_depth;           /* vla_saves in scope at the switch */
        int id;
        bool active;
    } switch_info;

    /* Entry block of the current function.  It stays unterminated while the
     * body is generated so a declaration that control flow never reaches in
     * sequence still gets storage; codegen_func branches it to the body. */
    anvil_block_t *alloca_block;

    /* Runtime lengths of the variable-length array dimensions evaluated in
     * the current function (C11 6.7.6.2p5: once, at the declaration), by
     * their bound expression, which a qualified copy of the array type
     * (const T for a typedef T) shares. */
    struct {
        const struct mcc_ast_node *bound;
        anvil_value_t *length;
    } *vla_lengths;
    size_t num_vla_lengths;
    size_t cap_vla_lengths;

    /* The variable-length arrays in scope where code is being generated,
     * outermost first: each declaration and the stack extent saved just
     * before its allocation.  Leaving the scope of one restores its extent,
     * which releases it and every later one (codegen_vla.c). */
    struct mcc_vla_save {
        const struct mcc_ast_node *decl;
        anvil_value_t *saved;
    } *vla_saves;
    size_t num_vla_saves;
    size_t cap_vla_saves;

    /* Gotos to labels not reached yet, checked when the label is (a jump
     * into an array's scope is an error).  One from the scope of an array
     * branches to `block`, completed then with the restore of the arrays
     * it leaves; `label` is NULL once done. */
    struct {
        const char *label;
        mcc_location_t location;
        anvil_block_t *block;
        struct mcc_vla_save *saves;
        size_t num_saves;
    } *vla_jumps;
    size_t num_vla_jumps;
    size_t cap_vla_jumps;
    
    /* -g: the name of the file located last and its debug file number. */
    const char *debug_name;
    unsigned debug_file;
    /* -g: the scalar debug types by name, and the records described
     * (completed once defined). */
    struct {
        const char *name;
        anvil_debug_type_t *type;
    } debug_scalars[CODEGEN_DEBUG_SCALAR_FORMS];
    size_t num_debug_scalars;
    mcc_type_t **debug_records;
    size_t num_debug_records;
    size_t cap_debug_records;
    /* -g: the enumerations defined with a tag, in source order. */
    mcc_type_t **debug_enums;
    size_t num_debug_enums;
    size_t cap_debug_enums;

    /* Local variable mapping (name -> anvil_value_t*) */
    struct {
        const char *name;
        anvil_value_t *value;
    } *locals;
    size_t num_locals;
    size_t cap_locals;
    
    /* String literal pool */
    struct {
        const char *str;
        anvil_value_t *value;
    } *strings;
    size_t num_strings;
    size_t cap_strings;
    
    /* Label mapping for goto; once a label is reached, the variable-length
     * array declarations in scope there */
    struct {
        const char *name;
        anvil_block_t *block;
        bool reached;
        const struct mcc_ast_node **vla_decls;
        size_t num_vla_decls;
    } *labels;
    size_t num_labels;
    size_t cap_labels;
    
    /* Function mapping (symbol -> anvil_func_t*, and the type it was
     * declared with) */
    struct {
        mcc_symbol_t *sym;
        anvil_func_t *func;
        anvil_type_t *type;
    } *funcs;
    size_t num_funcs;
    size_t cap_funcs;
    
    /* Label counter for unique block names */
    int label_counter;
    
    /* Optimization level */
    mcc_opt_level_t opt_level;
    
    /* Global variable cache (name -> anvil_value_t*) */
    struct {
        const char *name;
        anvil_value_t *value;
        bool is_defined;
    } *globals;
    size_t num_globals;
    size_t cap_globals;

    /* C's effective types as ANVIL alias classes (codegen_alias_class),
     * children of one root, each made on first use. */
    anvil_alias_class_t *alias_root;
    anvil_alias_class_t *alias_classes[MCC_ALIAS_CLASS_COUNT];
};

/* Code generator lifecycle */
mcc_codegen_t *mcc_codegen_create(mcc_context_t *ctx, mcc_symtab_t *symtab,
                                   mcc_type_context_t *types);
void mcc_codegen_destroy(mcc_codegen_t *cg);

/* Configuration */
bool mcc_codegen_set_target(mcc_codegen_t *cg, mcc_arch_t arch);
/* How code reaches symbols (shared object, PIE or static), on `anvil` set
 * for the options' target and ABI: -fPIC, -fPIE, -fno-pic or -fno-pie,
 * else the host toolchain's model where the backend has it, else the
 * target's default.  False (ANVIL's error set) when the backend refuses an
 * explicit model. */
bool mcc_codegen_apply_reloc_model(anvil_ctx_t *anvil, const mcc_options_t *options);
void mcc_codegen_set_opt_level(mcc_codegen_t *cg, mcc_opt_level_t level);

/* Main code generation entry point */
bool mcc_codegen_generate(mcc_codegen_t *cg, mcc_ast_node_t *ast);

/* Add AST from another file to the same module (multi-file support) */
bool mcc_codegen_add_ast(mcc_codegen_t *cg, mcc_ast_node_t *ast);
/* Declares the functions `ast` defines and the objects it defines with an
 * initializer, with their definitions' types, before any body or other
 * declaration refers to them; mcc_codegen_generate does it, and a
 * compilation of several units calls it for every unit first. */
bool mcc_codegen_declare_definitions(mcc_codegen_t *cg, mcc_ast_node_t *ast);

/* Finalize code generation after all files have been added */
bool mcc_codegen_finalize(mcc_codegen_t *cg);

/* Get generated code */
char *mcc_codegen_get_output(mcc_codegen_t *cg, size_t *len);

/* Declaration code generation */
void mcc_codegen_decl(mcc_codegen_t *cg, mcc_ast_node_t *decl);
void mcc_codegen_func(mcc_codegen_t *cg, mcc_ast_node_t *func);
void mcc_codegen_global_var(mcc_codegen_t *cg, mcc_ast_node_t *var);

/* Statement code generation */
void mcc_codegen_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_compound_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_if_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_while_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_do_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_for_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_switch_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);
void mcc_codegen_return_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt);

/* Expression code generation (returns ANVIL value) */
anvil_value_t *mcc_codegen_expr(mcc_codegen_t *cg, mcc_ast_node_t *expr);
anvil_value_t *mcc_codegen_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *expr);

/* Type conversion */
anvil_type_t *mcc_codegen_type(mcc_codegen_t *cg, mcc_type_t *type);

/* Helpers */
anvil_value_t *mcc_codegen_load(mcc_codegen_t *cg, anvil_value_t *ptr, mcc_type_t *type);
void mcc_codegen_store(mcc_codegen_t *cg, anvil_value_t *val, anvil_value_t *ptr);

#endif /* MCC_CODEGEN_H */
