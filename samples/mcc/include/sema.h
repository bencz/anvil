/*
 * MCC - Micro C Compiler
 * Semantic Analysis
 */

#ifndef MCC_SEMA_H
#define MCC_SEMA_H

/* Forward declaration */
typedef struct mcc_sema mcc_sema_t;

/* Semantic analyzer state */
struct mcc_sema {
    mcc_context_t *ctx;
    mcc_symtab_t *symtab;
    mcc_type_context_t *types;
    
    /* Current function being analyzed */
    mcc_symbol_t *current_func;
    mcc_type_t *current_return_type;
    
    /* Loop/switch nesting for break/continue */
    int loop_depth;
    int switch_depth;

    /* The callee of the call being analyzed while it is: a builtin's name
     * may stand only there. */
    mcc_ast_node_t *callee;
};

/* Semantic analyzer lifecycle */
mcc_sema_t *mcc_sema_create(mcc_context_t *ctx);
void mcc_sema_destroy(mcc_sema_t *sema);

/* Main analysis entry point */
bool mcc_sema_analyze(mcc_sema_t *sema, mcc_ast_node_t *ast);

/* Declaration analysis */
bool mcc_sema_analyze_decl(mcc_sema_t *sema, mcc_ast_node_t *decl);
bool mcc_sema_analyze_func_decl(mcc_sema_t *sema, mcc_ast_node_t *func);
bool mcc_sema_analyze_var_decl(mcc_sema_t *sema, mcc_ast_node_t *var);

/* Statement analysis */
bool mcc_sema_analyze_stmt(mcc_sema_t *sema, mcc_ast_node_t *stmt);
bool mcc_sema_analyze_compound_stmt(mcc_sema_t *sema, mcc_ast_node_t *stmt);

/* Expression analysis (returns resolved type) */
mcc_type_t *mcc_sema_analyze_expr(mcc_sema_t *sema, mcc_ast_node_t *expr);

/* Type checking helpers */
bool mcc_sema_check_assignment(mcc_sema_t *sema, mcc_type_t *lhs, mcc_type_t *rhs,
                                mcc_location_t loc);
bool mcc_sema_check_call(mcc_sema_t *sema, mcc_type_t *func_type,
                          mcc_ast_node_t **args, size_t num_args, mcc_location_t loc);
bool mcc_sema_check_return(mcc_sema_t *sema, mcc_type_t *expr_type, mcc_location_t loc);

/* Implicit conversions */
mcc_ast_node_t *mcc_sema_implicit_cast(mcc_sema_t *sema, mcc_ast_node_t *expr,
                                        mcc_type_t *target);

/* Constant expression evaluation */
bool mcc_sema_eval_const_expr(mcc_sema_t *sema, mcc_ast_node_t *expr, int64_t *result);

/* Where an integer constant expression is evaluated: the parser, before
 * semantic analysis (array bounds, enumerators, alignments), the semantic
 * pass, or code generation (static initializers).  `enumerator` gives the
 * value of an enumeration constant visible there.  Without
 * `report_errors`, an expression that is no constant (a division by zero)
 * only fails, and the caller reports it in its own terms. */
typedef struct mcc_const_env {
    mcc_context_t *ctx;
    mcc_type_context_t *types;
    bool (*enumerator)(void *data, const char *name, int64_t *value);
    void *data;
    bool report_errors;
} mcc_const_env_t;

/* The enumerator of an mcc_symtab_t *`symtab` (mcc_const_env_t.enumerator). */
bool mcc_symtab_enumerator(void *symtab, const char *name, int64_t *value);

/* Evaluates integer constant expression `expr` (C11 6.6p6) at the width
 * of its type: nodes without a type take the one C gives them.  Signed
 * overflow wraps with a warning; division by zero and shift counts out of
 * range are errors.  Returns false when `expr` is not one; `result` holds
 * the value's bits at its type's width, sign-extended from there whatever
 * the signedness (an unsigned int 0xffffffff is -1). */
bool mcc_eval_int_constant(const mcc_const_env_t *env, mcc_ast_node_t *expr, int64_t *result);

/* Dump functions */
void mcc_sema_dump(mcc_sema_t *sema, FILE *out);
void mcc_sema_dump_full(mcc_sema_t *sema, mcc_ast_node_t *ast, FILE *out);
void mcc_sema_dump_symtab(mcc_sema_t *sema, FILE *out);
void mcc_sema_dump_globals(mcc_sema_t *sema, FILE *out);
void mcc_sema_dump_verbose(mcc_sema_t *sema, mcc_ast_node_t *ast, FILE *out);

#endif /* MCC_SEMA_H */
