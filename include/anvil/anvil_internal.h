/*
 * ANVIL - Internal structures and definitions
 * This header is not part of the public API
 */

#ifndef ANVIL_INTERNAL_H
#define ANVIL_INTERNAL_H

#include "anvil.h"
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An effect public masks do not carry: the call may read or write memory
 * not based on its pointer arguments.  A callee's contract that reads or
 * writes memory has it unless anvil_func_set_argument_memory_only says
 * otherwise. */
#define ANVIL_EFFECT_OTHER_MEMORY (1u << 7)
#define ANVIL_CALL_EFFECTS_ALL (ANVIL_EFFECT_ALL | ANVIL_EFFECT_OTHER_MEMORY)
_Static_assert((ANVIL_EFFECT_ALL & ANVIL_EFFECT_OTHER_MEMORY) == 0, "the internal effect bit lies outside the public masks");

/* The effects a call may have, OTHER_MEMORY included: its direct callee's
 * contract (anvil_func_get_effects, anvil_func_get_argument_memory_only)
 * less what the module run ruled out of the callee's body;
 * ANVIL_CALL_EFFECTS_ALL for an indirect call.  A by-value argument adds
 * the read of its object, which the call may copy, and a trap unless that
 * object is known to be there (anvil_memory_cannot_fault). */
unsigned anvil_instr_call_effects(const anvil_instr_t *instr);
/* The function a call names directly (through its constant address too),
 * or NULL for an indirect call or another instruction. */
anvil_func_t *anvil_instr_direct_callee(const anvil_instr_t *instr);
bool anvil_op_is_atomic(anvil_op_t op);

/* The masked vector accesses, MASKED_LOAD and MASKED_STORE. */
static inline bool anvil_op_is_masked_access(anvil_op_t op)
{
    return op == ANVIL_OP_MASKED_LOAD || op == ANVIL_OP_MASKED_STORE;
}

/* The block memory operations, ANVIL_OP_MEM_COPY to ANVIL_OP_MEM_COMPARE,
 * and an operation's index among them. */
enum { ANVIL_MEM_OPS = ANVIL_OP_MEM_COMPARE - ANVIL_OP_MEM_COPY + 1 };
static inline bool anvil_op_is_mem(anvil_op_t op)
{
    return op >= ANVIL_OP_MEM_COPY && op <= ANVIL_OP_MEM_COMPARE;
}
static inline size_t anvil_mem_op_index(anvil_op_t op)
{
    return (size_t)(op - ANVIL_OP_MEM_COPY);
}
/* A block memory operation's operands: the first pointer, the second
 * pointer or a fill's value, and the size. */
enum { ANVIL_MEM_OPERAND_DST = 0, ANVIL_MEM_OPERAND_SRC = 1, ANVIL_MEM_OPERAND_SIZE = 2 };
/* Whether a block memory operation writes memory (all but COMPARE) and
 * reads it through its second operand (COPY, MOVE, COMPARE; COMPARE also
 * reads through its first). */
static inline bool anvil_mem_op_writes(anvil_op_t op)
{
    return anvil_op_is_mem(op) && op != ANVIL_OP_MEM_COMPARE;
}
static inline bool anvil_mem_op_reads_source(anvil_op_t op)
{
    return anvil_op_is_mem(op) && op != ANVIL_OP_MEM_FILL;
}
/* Rewrites every block memory operation of `mod` the backend does not
 * perform natively (anvil_backend_ops_t.mem_lowering) into the shared
 * expansion or a call of the module's routine (src/opt/mem_lower.c); code
 * generation runs it at every optimization level.  A failure (no memory)
 * leaves every function verifiable, each operation lowered or as it was. */
anvil_error_t anvil_lower_mem_ops(anvil_module_t *mod);
/* Decimal operations on small packed fields that the backend lowers as
 * integers (anvil_backend_ops_t.decimal_lowering) expanded into loads,
 * integer arithmetic and stores (src/opt/decimal_lower.c); code generation
 * runs it from ANVIL_OPT_BASIC, before the optimizer.  A failure (no
 * memory) leaves every function verifiable, each operation expanded or as
 * it was. */
anvil_error_t anvil_lower_decimal_ops(anvil_module_t *mod);

/* What an operation is, one table for every pass (src/core/op_info.c). */
enum {
    ANVIL_OPF_TERMINATOR = 1u << 0,  /* ends its block */
    ANVIL_OPF_COMMUTATIVE = 1u << 1, /* its two operands may swap */
    ANVIL_OPF_TRAPS = 1u << 2,       /* may trap (division by zero, a faulting access) */
    ANVIL_OPF_MEMORY = 1u << 3,      /* reads or writes memory or the stack */
    ANVIL_OPF_FP_ENV = 1u << 4,      /* reads or changes the floating-point environment */
    ANVIL_OPF_PURE = 1u << 5,        /* its result depends on its operands alone: two alike compute one value */
    ANVIL_OPF_RESULT = 1u << 6,      /* defines a value (a call's callee type decides instead) */
    ANVIL_OPF_LANES = 1u << 7,       /* has a lane-wise vector form (anvil_vector_mir_form); a fixed operand count */
    ANVIL_OPF_COUNT = 1u << 8,       /* its second operand is a shift amount, of any integer width (shifts, rotates) */
};

#define ANVIL_OP_OPERANDS_UNBOUNDED UCHAR_MAX

typedef struct {
    const char *name; /* in dumps; NULL for none */
    unsigned flags;
    unsigned char min_operands;
    unsigned char max_operands; /* ANVIL_OP_OPERANDS_UNBOUNDED: no limit */
} anvil_op_info_t;

const anvil_op_info_t *anvil_op_info(anvil_op_t op);
bool anvil_op_operand_count_valid(anvil_op_t op, size_t count);

static inline bool anvil_op_has(anvil_op_t op, unsigned flags)
{
    return (anvil_op_info(op)->flags & flags) != 0;
}

/* The IR's compare predicates, one set (the MachineIR names,
 * anvil_mir_op_is_compare and anvil_mir_op_is_any_compare, mean the same):
 * an integer compare (CMP_EQ to CMP_UGE), one of order (CMP_LT to
 * CMP_UGE), one of unsigned order (CMP_ULT to CMP_UGE), and an integer or
 * FP compare (FCMP too). */
static inline bool anvil_op_is_compare(anvil_op_t op)
{
    return op >= ANVIL_OP_CMP_EQ && op <= ANVIL_OP_CMP_UGE;
}

static inline bool anvil_op_is_order_compare(anvil_op_t op)
{
    return op >= ANVIL_OP_CMP_LT && op <= ANVIL_OP_CMP_UGE;
}

static inline bool anvil_op_is_unsigned_compare(anvil_op_t op)
{
    return op >= ANVIL_OP_CMP_ULT && op <= ANVIL_OP_CMP_UGE;
}

static inline bool anvil_op_is_any_compare(anvil_op_t op)
{
    return op == ANVIL_OP_FCMP || anvil_op_is_compare(op);
}

/* A compare at `compare_bits` of a value read from a `bits`-wide integer
 * through `extension` (ANVIL_OP_ZEXT or ANVIL_OP_SEXT, which widens it, or
 * ANVIL_OP_NOP: read as it is, `compare_bits` equal to `bits`), under
 * equality or an order (unsigned or signed): whether the narrow values
 * compare alike under the order *narrow_unsigned says.  A zero-extended
 * value orders as unsigned and a sign-extended one as signed, whatever the
 * order's own signedness; a sign-extended value under an unsigned order
 * gives false.  For equality *narrow_unsigned tells a zero extension. */
bool anvil_narrow_compare_order(unsigned bits, anvil_op_t extension, bool equality, bool is_unsigned, unsigned compare_bits, bool *narrow_unsigned);

/* The same compare against the constant `value` (its low `compare_bits`):
 * the narrow constant *narrow (its low `bits`, zero-extended when
 * *narrow_unsigned, sign-extended otherwise) that the narrow values compare
 * with alike, every stored value.  A constant outside the extended value's
 * range (which makes the outcome constant) gives false. */
bool anvil_narrow_compare_constant(unsigned bits, anvil_op_t extension, bool equality, bool is_unsigned, unsigned compare_bits, int64_t value,
                                   int64_t *narrow, bool *narrow_unsigned);
/* A signed order (CMP_LT to CMP_GE). */
static inline bool anvil_op_is_signed_compare(anvil_op_t op)
{
    return op >= ANVIL_OP_CMP_LT && op <= ANVIL_OP_CMP_GE;
}

/* The unsigned order of the signed order `op` (< to u<, ...); any other
 * opcode itself. */
static inline anvil_op_t anvil_op_unsigned_order(anvil_op_t op)
{
    return anvil_op_is_signed_compare(op) ? (anvil_op_t)(op - ANVIL_OP_CMP_LT + ANVIL_OP_CMP_ULT) : op;
}

/* The integer compare holding for (b, a) where `op` holds for (a, b)
 * (< and >, <= and >= exchange; == and != stay); NOP for another opcode. */
static inline anvil_op_t anvil_op_swapped_compare(anvil_op_t op)
{
    switch (op) {
    case ANVIL_OP_CMP_EQ: return ANVIL_OP_CMP_EQ;
    case ANVIL_OP_CMP_NE: return ANVIL_OP_CMP_NE;
    case ANVIL_OP_CMP_LT: return ANVIL_OP_CMP_GT;
    case ANVIL_OP_CMP_LE: return ANVIL_OP_CMP_GE;
    case ANVIL_OP_CMP_GT: return ANVIL_OP_CMP_LT;
    case ANVIL_OP_CMP_GE: return ANVIL_OP_CMP_LE;
    case ANVIL_OP_CMP_ULT: return ANVIL_OP_CMP_UGT;
    case ANVIL_OP_CMP_ULE: return ANVIL_OP_CMP_UGE;
    case ANVIL_OP_CMP_UGT: return ANVIL_OP_CMP_ULT;
    case ANVIL_OP_CMP_UGE: return ANVIL_OP_CMP_ULE;
    default: return ANVIL_OP_NOP;
    }
}

/* Whether the integer compare `op` holds for two equal operands (==, <=,
 * >=, u<=, u>=). */
static inline bool anvil_op_holds_for_equal(anvil_op_t op)
{
    return op == ANVIL_OP_CMP_EQ || op == ANVIL_OP_CMP_LE || op == ANVIL_OP_CMP_GE || op == ANVIL_OP_CMP_ULE || op == ANVIL_OP_CMP_UGE;
}


/* SHL, SHR or SAR: the operations with a count but rotates. */
static inline bool anvil_op_is_shift(anvil_op_t op)
{
    return anvil_op_has(op, ANVIL_OPF_COUNT) && op != ANVIL_OP_ROTL;
}

bool anvil_atomic_info_valid(anvil_op_t op, const anvil_atomic_info_t *info);
bool anvil_atomic_type_valid(const anvil_type_t *type);
anvil_block_t *anvil_block_prepare(anvil_func_t *func, const char *name);
void anvil_func_append_block(anvil_func_t *func, anvil_block_t *block);
/* Ends `block` at `at`: the instructions after it move to the end of
 * prepared block `rest`, which also takes `block`'s place as the incoming
 * block of the PHIs of the function's blocks. */
void anvil_block_split_after(anvil_block_t *block, anvil_instr_t *at, anvil_block_t *rest);
/* Links prepared `block` into the function right after `anchor`. */
void anvil_func_insert_block_after(anvil_func_t *func, anvil_block_t *anchor, anvil_block_t *block);
void anvil_block_append_prepared(anvil_block_t *block, anvil_instr_t *instr);

/* String buffer for code generation */
typedef struct anvil_strbuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} anvil_strbuf_t;

/* Value kinds */
typedef enum {
    ANVIL_VAL_CONST_INT,
    ANVIL_VAL_CONST_FLOAT,
    ANVIL_VAL_CONST_DECIMAL,
    ANVIL_VAL_CONST_NULL,
    ANVIL_VAL_CONST_STRING,
    ANVIL_VAL_CONST_ZERO,       /* an aggregate of zero bytes (anvil_const_zero) */
    ANVIL_VAL_CONST_ARRAY,
    ANVIL_VAL_CONST_STRUCT,
    ANVIL_VAL_CONST_SYMBOL_ADDR,
    ANVIL_VAL_CONST_GEP,
    ANVIL_VAL_GLOBAL,
    ANVIL_VAL_FUNC,
    ANVIL_VAL_PARAM,
    ANVIL_VAL_INSTR,
    ANVIL_VAL_BLOCK
} anvil_val_kind_t;

/* Instruction structure */
typedef struct anvil_instr {
    anvil_op_t op;
    anvil_fcmp_pred_t fcmp_pred;
    /* WIDEN_LOW/HIGH, NARROW: the conversion applied to each lane (an
     * integer or FP cast, ANVIL_OP_ZEXT to ANVIL_OP_UITOFP). */
    anvil_op_t lane_cast;
    anvil_cc_t call_cc;
    anvil_memory_access_t memory_access;
    /* A block memory operation: what its second pointer is known to be a
     * multiple of (memory_access.alignment is the first's; 0: nothing). */
    size_t source_alignment;
    anvil_atomic_info_t atomic;
    /* ADD/SUB/MUL/NEG on integers: the exact result fits the result type
     * under its signedness; TRUNC: exact, the source is the result extended;
     * SDIV/UDIV: exact, the dividend a multiple of the divisor
     * (anvil_set_no_wrap). */
    bool no_wrap;
    /* The marks of anvil_opt_prepare_codegen, set and cleared there and
     * cleared when anvil_module_codegen ends.  sign_unobserved: a LOAD of a
     * signed integer narrower than 64 bits whose sign no reader observes,
     * which a backend may load zero-extended.  operand_nonzero: a CTLZ or
     * CTTZ whose count of a zero operand is never read, which a backend may
     * count without the zero case.  upper_half_zero, upper_half_sign: an
     * integer result twice the target's word whose upper half is zero, or
     * copies of its lower half's sign bit (both for a value of the lower
     * half's non-negative signed range). */
    bool sign_unobserved;
    bool operand_nonzero;
    bool upper_half_zero;
    bool upper_half_sign;
    /* Where it comes from in the source (doc/IR.md, "Source locations"). */
    anvil_debug_loc_t loc;
    anvil_value_t *result;
    anvil_value_t **operands;
    size_t num_operands;
    size_t operands_capacity;
    anvil_block_t *parent;
    struct anvil_instr *prev;
    struct anvil_instr *next;
    
    /* For PHI nodes */
    anvil_block_t **phi_blocks;
    size_t num_phi_incoming;
    size_t phi_capacity;
    
    /* For branch instructions */
    anvil_block_t *true_block;
    anvil_block_t *false_block;

    /* For switch terminators. The selector is operands[0]; each case value is
     * operands[1 + i], and switch_blocks[i] is its destination. true_block is
     * the default destination. */
    anvil_block_t **switch_blocks;
    size_t num_switch_cases;
    size_t switch_capacity;

    /* BR_COND and SWITCH: the successors' weights
     * (anvil_block_set_branch_weights), in successor order; they count only
     * while branch_weight_count is the terminator's successor count
     * (anvil_branch_weights). */
    uint32_t *branch_weights;
    size_t branch_weight_count;

    /* CALL: per-argument attributes (anvil_param_attr_t) when an unnamed
     * argument carries one; NULL otherwise (see anvil_call_arg_attr). */
    uint8_t *call_arg_attrs;
    
    /* For struct_gep - stores struct type for offset calculation */
    anvil_type_t *aux_type;
    anvil_ctx_t *owner_ctx;
    anvil_module_t *owner_module;
    struct anvil_instr *ctx_next_owned;
} anvil_instr_t;

/* Value structure */
struct anvil_value {
    anvil_val_kind_t kind;
    anvil_type_t *type;
    anvil_ctx_t *owner_ctx;
    anvil_module_t *owner_module; /* NULL only for context-wide constants. */
    char *name;
    uint32_t id;

    struct anvil_value *ctx_next_owned;
    struct anvil_value *symbol_next;
    
    union {
        int64_t i;
        uint64_t u;
        double f;
        char *decimal;
        const char *str;
        anvil_instr_t *instr;
        anvil_func_t *func;
        struct {
            anvil_linkage_t linkage;
            anvil_value_t *init;
            bool is_declaration;
            bool is_constant;   /* never written after initialization */
            size_t align;       /* anvil_global_set_alignment (0: the type's) */
        } global;
        struct {
            size_t index;
            anvil_func_t *func;
        } param;
        struct {
            anvil_value_t **elements;
            size_t num_elements;
            /* Union constants hold one element: this member's value. */
            size_t union_member;
        } aggregate;
        struct {
            anvil_value_t *symbol;
            anvil_value_t *base;
            anvil_type_t *source_type;
            anvil_value_t **indices;
            size_t num_indices;
            int64_t addend;
        } reloc;
    } data;
};

/* Type structure */
struct anvil_type {
    anvil_type_kind_t kind;
    size_t size;           /* Size in bytes (target-dependent) */
    size_t align;          /* Alignment in bytes */
    size_t preferred_align;
    bool is_signed;
    anvil_ctx_t *owner_ctx;

    /* Linked list used by the context to track every type it owns so they
     * can be freed in anvil_ctx_destroy. Previously composite types (ptr,
     * struct, array, func) leaked on every call because nothing tracked
     * them. */
    struct anvil_type *ctx_next;

    union {
        /* Pointer type */
        anvil_type_t *pointee;

        /* Array type */
        struct {
            anvil_type_t *elem;
            size_t count;
        } array;

        struct {
            anvil_type_t *element;
            size_t lanes;
        } vector;

        /* Struct type */
        struct {
            char *name;
            anvil_type_t **fields;
            size_t *offsets;
            size_t num_fields;
            bool packed;
            bool is_union;   /* every field at offset 0 */
            bool identified;
            bool complete;
            struct anvil_type *symbol_next;
        } struc;

        /* Decimal type */
        struct {
            anvil_decimal_encoding_t encoding;
            unsigned precision;
            unsigned scale;
            bool is_signed;
        } decimal;

        /* Function type */
        struct {
            anvil_type_t *ret;
            anvil_type_t **params;
            size_t num_params;
            bool variadic;
            anvil_cc_t cc;
            /* NULL when every parameter is ANVIL_PARAM_PLAIN. */
            unsigned char *param_attrs;
        } func;
    } data;
};

/* Basic block structure */
struct anvil_block {
    char *name;
    anvil_func_t *parent;
    anvil_module_t *owner_module;
    anvil_instr_t *first;
    anvil_instr_t *last;
    struct anvil_block *next;
    uint32_t id;
    struct anvil_block *ctx_next_owned;

    /* Equal to the parent's verify_epoch while the verifier knows this
     * block is linked into the function (constant-time membership). */
    uint64_t verify_epoch;
    
    /* For control flow analysis */
    anvil_block_t **preds;
    size_t num_preds;
    anvil_block_t **succs;
    size_t num_succs;

    /* Header of a loop that already has a vector copy (it now runs the
     * remaining iterations); the loop vectorizer leaves it alone. */
    bool vectorized;
    /* Header of a vector loop's remainder (at most remainder_trips
     * iterations) left to a vector copy of at most remainder_bytes (an
     * epilogue); 0 when the loop is not one. */
    uint16_t remainder_bytes;
    uint16_t remainder_trips;
    /* While the loop vectorizer runs (it clears it before returning): the
     * vector loop's overlap and alignment verdict, which the epilogue's
     * checks would only repeat; NULL when there is none. */
    anvil_value_t *remainder_checked;
    /* Header of a loop runtime unrolling already handled (both loops);
     * neither unrolling pass takes it again. */
    bool unrolled;
    /* Rarely runs (anvil_block_set_cold). */
    bool cold;
};

/* Function structure */
typedef enum {
    ANVIL_CALL_CYCLE_UNKNOWN,
    ANVIL_CALL_CYCLE_NONE,
    ANVIL_CALL_CYCLE_MEMBER
} anvil_call_cycle_t;

/* The inliner's growth budget for a function (anvil_pass_inline): the
 * instructions inlining may still add. Outside a pass manager run there is
 * none kept: each run of the pass has a full one. A run starts it OPEN; the
 * inliner's first run sets it and the later runs only spend it, so cleanup
 * that shrinks the function never refunds it and the pipeline reaches a
 * fixed point. */
typedef enum {
    ANVIL_INLINE_BUDGET_NONE,
    ANVIL_INLINE_BUDGET_OPEN,
    ANVIL_INLINE_BUDGET_SET
} anvil_inline_budget_t;

struct anvil_func {
    char *name;
    anvil_type_t *type;
    anvil_linkage_t linkage;
    anvil_module_t *parent;
    anvil_ctx_t *owner_ctx;
    struct anvil_func *ctx_next_owned;
    
    anvil_value_t **params;
    size_t num_params;
    
    anvil_block_t *entry;
    anvil_block_t *blocks;
    anvil_block_t *last_block;  /* Tail of singly-linked blocks list, for O(1) append. */
    size_t num_blocks;
    
    struct anvil_func *next;
    uint32_t id;
    /* While the pass manager runs a module: whether the function lies on a
     * cycle of direct calls (anvil_opt_call_cycles). */
    anvil_call_cycle_t call_cycle;
    /* While the pass manager runs the function: the inliner's budget and,
     * once SET, the instructions inlining may still add in this run. */
    anvil_inline_budget_t inline_budget;
    size_t inline_allowance;
    
    /* Stack frame info */
    size_t stack_size;
    size_t max_call_args;
    
    /* Declaration only (no body) - for external functions */
    bool is_declaration;
    
    /* Associated value for use in calls */
    anvil_value_t *value;
    unsigned effects;
    bool effects_explicit;
    bool argument_memory_only;
    /* While the pass manager runs a module: the effects its body was
     * shown not to have once its own optimization finished
     * (anvil_opt_infer_call_effects); zero otherwise. */
    unsigned effects_ruled_out;
    bool fp_vectorization;
    bool fp_reassociation;
    bool fp_contraction;
    /* anvil_func_set_fp_environment_access(func, true) */
    bool fp_environment_accessed;
    /* anvil_func_set_tail_calls */
    bool tail_calls;
    /* anvil_func_set_loop_idioms */
    bool loop_idioms;
    /* anvil_func_set_debug_loc, anvil_func_set_debug_type */
    anvil_debug_loc_t debug_loc;
    anvil_debug_type_t *debug_type;
    /* Its locals (anvil_debug_declare_variable), in declaration order; the
     * module owns them. */
    struct anvil_debug_variable *debug_variables;
    struct anvil_debug_variable *last_debug_variable;
    /* anvil_func_set_cold, anvil_func_set_noreturn */
    bool cold;
    bool noreturn;
    struct anvil_cfg *cfg_cache;

    /* Open-addressing table of the names of every block created for this
     * function (borrowed from the blocks).  A repeated name, such as one
     * "loop.preheader" per loop, is made unique so emitted labels never
     * collide; each entry remembers the next suffix to try for that name,
     * keeping repeated creation amortized constant time. */
    struct anvil_block_name {
        const char *name;
        unsigned long next_suffix;
    } *block_names;
    size_t block_name_capacity;
    size_t block_name_count;

    /* Advanced on every verification; see anvil_block.verify_epoch. */
    uint64_t verify_epoch;
};

/* Global variable */
typedef struct anvil_global {
    anvil_value_t *value;
    struct anvil_global *next;
} anvil_global_t;

/* A source file of a module's debug file table (anvil_module_add_debug_file). */
typedef struct anvil_debug_file {
    char *name;
    char *directory; /* NULL: none */
} anvil_debug_file_t;

typedef enum {
    ANVIL_DEBUG_TYPE_BASE,
    ANVIL_DEBUG_TYPE_POINTER,
    ANVIL_DEBUG_TYPE_STRUCT,
    ANVIL_DEBUG_TYPE_UNION,
    ANVIL_DEBUG_TYPE_ARRAY,
    ANVIL_DEBUG_TYPE_FUNCTION,
    ANVIL_DEBUG_TYPE_TYPEDEF,
    ANVIL_DEBUG_TYPE_CONST,
    ANVIL_DEBUG_TYPE_VOLATILE,
    ANVIL_DEBUG_TYPE_ENUM
} anvil_debug_type_kind_t;

/* A structure's member, a function type's parameter (its type only) or an
 * enumeration's value (its name and value). */
typedef struct anvil_debug_member {
    char *name;
    anvil_debug_type_t *type;
    size_t offset;
    unsigned bit_size;
    unsigned bit_offset;
    int64_t value;
} anvil_debug_member_t;

/* A debug type (anvil_debug_type_*), owned by its module. */
struct anvil_debug_type {
    anvil_debug_type_kind_t kind;
    anvil_module_t *module;
    char *name;                /* NULL: none */
    size_t size;               /* bytes */
    anvil_debug_encoding_t encoding;
    unsigned digits;           /* a decimal's (anvil_debug_type_set_decimal) */
    int scale;
    anvil_debug_decimal_sign_t sign;
    bool is_signed;            /* an enumeration's */
    anvil_debug_type_t *target; /* pointee, element, result, aliased or qualified type */
    size_t count;              /* an array's elements */
    bool variadic;             /* a function type's */
    bool prototyped;
    anvil_debug_member_t *members;
    size_t num_members;
    size_t member_capacity;
    size_t index;              /* creation order in the module */
    anvil_debug_type_t *next;
};

static inline bool anvil_debug_encoding_is_decimal(anvil_debug_encoding_t encoding)
{
    return encoding == ANVIL_DEBUG_ENCODING_PACKED_DECIMAL || encoding == ANVIL_DEBUG_ENCODING_NUMERIC_STRING;
}

/* A source variable (anvil_debug_declare_variable, anvil_debug_declare_global). */
typedef struct anvil_debug_variable {
    char *name;
    anvil_debug_type_t *type;
    unsigned file;
    unsigned line;
    unsigned arg_no;
    const anvil_instr_t *alloca;   /* a local's memory */
    const anvil_value_t *global;   /* a global's */
    struct anvil_debug_variable *next;         /* the module's variables */
    struct anvil_debug_variable *next_in_func; /* the function's locals */
} anvil_debug_variable_t;

/* Module structure */
struct anvil_module {
    char *name;
    anvil_ctx_t *ctx;
    
    anvil_func_t *funcs;
    size_t num_funcs;
    
    anvil_global_t *globals;
    size_t num_globals;

    anvil_value_t **symbol_buckets;
    size_t symbol_bucket_count;
    anvil_value_t **symbols;
    size_t num_symbols;
    size_t symbol_capacity;
    
    /* String table for constants */
    struct {
        const char **strings;
        size_t count;
        size_t cap;
    } strings;
    
    /* The debug file table: file N is debug_files[N - 1]. */
    anvil_debug_file_t *debug_files;
    size_t num_debug_files;
    size_t debug_file_capacity;
    anvil_debug_language_t debug_language;
    char *debug_producer;      /* NULL: "ANVIL" */
    anvil_debug_type_t *debug_types;
    anvil_debug_type_t *last_debug_type;
    size_t num_debug_types;
    /* Every variable declared in the module, locals and globals, in order. */
    anvil_debug_variable_t *debug_variables;
    anvil_debug_variable_t *last_debug_variable;
    /* While module code generation runs: the compile unit its functions'
     * debug entries go to (the backends' dwarf.h; NULL: none). */
    struct anvil_dwarf_unit *debug_unit;

    struct anvil_module *next;

    /* The routines of the block memory operations, indexed by
     * anvil_mem_op_index (NULL: none). */
    char *mem_routines[ANVIL_MEM_OPS];

    /* A destroyed module stays as an empty tombstone until its context is
     * destroyed, so objects that still name it never alias a new module and
     * destruction need not visit every object of the context. */
    bool destroyed;
};

/* Backend structure */
struct anvil_backend {
    const anvil_backend_ops_t *ops;
    anvil_ctx_t *ctx;
    anvil_syntax_t syntax;
    void *priv;
};

/* The backends' get_arch_info: the architecture's one descriptor (the
 * core table, anvil_arch_get_info). */
const anvil_arch_info_t *anvil_backend_arch_info(anvil_backend_t *be);
/* The alignment in bytes (1: none) the context's CPU model wants for hot
 * loop headers, and the most padding it spends on one (0: any). */
unsigned anvil_ctx_loop_alignment(const anvil_ctx_t *ctx, unsigned *max_skip);

/* Whether the target prices `op` on a `bits`-wide word (32 or 64) in the
 * scalar shape: one instruction of its own (ROTL among them). */
bool anvil_bit_form_priced(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits);

/* How the shared lowering (ir_lower_bits.c) computes a bit operation on a
 * word (32 or 64 bits): the target's form, a 32-bit leading count from the
 * 64-bit one, a trailing count from the population or the leading count
 * of the zeros below the lowest one bit or by a de Bruijn lookup, a 64-bit
 * byte swap from the 32-bit ones of its halves, or the generic sequence:
 * the cheapest by the target's prices of the counts and the instructions
 * around them, the target's form first on a tie.  It lives in the core, not
 * the backends' shared lowering, because the optimizer asks it too
 * (anvil_bit_operation_native: an idiom becomes CTPOP, CTLZ, CTTZ or BSWAP
 * only where that is not the generic sequence), and the optimizer does
 * not depend on the backends; it reads only the target's cost hook. */
typedef enum {
    ANVIL_BIT_ROUTE_GENERIC,
    ANVIL_BIT_ROUTE_PRICED,
    ANVIL_BIT_ROUTE_WIDER,
    ANVIL_BIT_ROUTE_POPULATION,
    ANVIL_BIT_ROUTE_LEADING,
    ANVIL_BIT_ROUTE_HALVES,
    ANVIL_BIT_ROUTE_TABLE,
} anvil_bit_route_t;

anvil_bit_route_t anvil_bit_route(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits);
/* Whether `op` on a `bits`-wide integer avoids the generic sequence: its
 * word's route (a narrow integer through its 32-bit extension, a value of
 * two words through its words) is not ANVIL_BIT_ROUTE_GENERIC. */
bool anvil_bit_operation_native(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits);
/* What `op` (CTPOP, CTLZ, CTTZ or BSWAP) on a `bits`-wide integer costs by
 * its word's route (anvil_bit_route), in the cost hook's units, twice for
 * a value of two words; 0 for another operation or width. */
unsigned anvil_bit_operation_cost(anvil_ctx_t *ctx, anvil_op_t op, unsigned bits);
/* The `bits`-bit value repeating the `period`-bit `pattern`: the masks of
 * the SWAR population count are 0x5, 0x3 (period 4), 0x0f and 0x01 (period
 * 8). */
uint64_t anvil_repeated_pattern(uint64_t pattern, unsigned period, unsigned bits);
/* The bits `value` occupies: the position above its highest one (0 for
 * zero). */
static inline unsigned anvil_bit_length(uint64_t value)
{
    unsigned bits = 0;
    for (; value; value >>= 1)
        bits++;
    return bits;
}

/* An alias class (anvil_alias_class_create): its tree's root and its depth
 * in it decide containment. */
struct anvil_alias_class {
    const anvil_ctx_t *ctx;
    const anvil_alias_class_t *parent;
    const anvil_alias_class_t *root;
    size_t depth;
    char *name;
    anvil_alias_class_t *next; /* the context's list */
};

/* Context structure */
/* Allocation-failure injection for tests: once enabled, `after`
 * allocations succeed and the next ones fail. */
typedef struct {
    bool enabled;
    size_t after;
} anvil_alloc_fail_t;

/* Whether the allocation being made fails, counting it down. */
static inline bool anvil_alloc_fail_next(anvil_alloc_fail_t *fail)
{
    if (!fail->enabled)
        return false;
    if (fail->after == 0)
        return true;
    fail->after--;
    return false;
}

struct anvil_ctx {
    anvil_arch_t arch;
    anvil_output_t output;
    anvil_syntax_t syntax;
    anvil_fp_format_t fp_format;  /* Floating-point format */
    bool fp_environment_accessed; /* anvil_ctx_set_fp_environment_access(ctx, true) */
    anvil_abi_t abi;              /* OS ABI / platform variant */
    anvil_reloc_model_t reloc_model; /* as set; DEFAULT until then */
    anvil_data_layout_t data_layout;
    bool target_configured;
    bool target_frozen;
    
    /* CPU model and features */
    anvil_cpu_model_t cpu_model;       /* Specific CPU model */
    anvil_cpu_features_t cpu_features; /* Active CPU features (from model + overrides) */
    anvil_cpu_features_t features_enabled;  /* Manually enabled features */
    anvil_cpu_features_t features_disabled; /* Manually disabled features */
    /* anvil_ctx_get_arch_info's answer, for arch_info_arch and
     * arch_info_features (arch_info_valid). */
    anvil_arch_info_t arch_info;
    anvil_arch_t arch_info_arch;
    anvil_cpu_features_t arch_info_features;
    bool arch_info_valid;
    /* anvil_test_set_aligned_access_bytes (0: the descriptor's). */
    uint8_t test_aligned_access_bytes;
    
    anvil_backend_t *backend;
    size_t vector_width_limit;  /* anvil_ctx_set_vector_width_limit */
    anvil_schedule_mode_t schedule_mode;  /* anvil_ctx_set_scheduling */
    FILE *mir_dump;  /* anvil_ctx_set_mir_dump */
    
    /* Current insertion cursor. New instructions are inserted after it. */
    anvil_block_t *insert_block;
    anvil_instr_t *insert_point;
    /* The location instructions built next take (anvil_set_debug_loc). */
    anvil_debug_loc_t debug_loc;
    
    /* Type cache */
    anvil_type_t *type_void;
    anvil_type_t *type_i1;
    anvil_type_t *type_i8;
    anvil_type_t *type_i16;
    anvil_type_t *type_i32;
    anvil_type_t *type_i64;
    anvil_type_t *type_u8;
    anvil_type_t *type_u16;
    anvil_type_t *type_u32;
    anvil_type_t *type_u64;
    anvil_type_t *type_f32;
    anvil_type_t *type_f64;
    anvil_type_t *type_ptr_i8;   /* Cached i8*; most common composite type. */
    anvil_type_t *type_ptr_void; /* Cached void*. */

    /* Head of the linked list of fully initialized types owned by this
     * context.  Types are linked only after construction succeeds. */
    anvil_type_t *types;
    anvil_type_t **named_struct_buckets;
    size_t named_struct_bucket_count;
    size_t named_struct_count;

    /* Allocation registries are independent from live CFG/list topology. */
    anvil_value_t *owned_values;
    anvil_instr_t *owned_instrs;
    anvil_block_t *owned_blocks;
    anvil_func_t *owned_funcs;
    anvil_alias_class_t *alias_classes; /* anvil_alias_class_create, newest first */
    
    /* Modules */
    anvil_module_t *modules;
    anvil_module_t *destroyed_modules;  /* tombstones, freed with the ctx */
    
    /* ID counters */
    uint32_t next_value_id;
    uint32_t next_block_id;
    uint32_t next_func_id;
    
    /* Error handling */
    char error_msg[256];
    anvil_error_t last_error;
    anvil_alloc_fail_t alloc_fail;
    
    /* Optimization */
    struct anvil_pass_manager *pass_manager;
    int opt_level;  /* anvil_opt_level_t */
};

/* The integer as wide as a pointer, signed or unsigned: what an address
minus another, or a count of its bytes, takes (passes and lowering alike). */
static inline anvil_type_t *anvil_address_integer(anvil_ctx_t *ctx, bool is_signed)
{
    bool wide = ctx->data_layout.pointer.size == 8;
    return is_signed ? (wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx)) : (wide ? anvil_type_u64(ctx) : anvil_type_u32(ctx));
}

/* A byte offset `value` of an address, as the signed integer as wide as a
 * pointer (anvil_address_integer). */
static inline anvil_value_t *anvil_address_offset(anvil_ctx_t *ctx, int64_t value)
{
    return anvil_address_integer(ctx, true)->size == 8 ? anvil_const_i64(ctx, value) : anvil_const_i32(ctx, (int32_t)value);
}

/* `value` as a constant of integer type `type` (NULL for another type). */
static inline anvil_value_t *anvil_const_int_typed(anvil_ctx_t *ctx, const anvil_type_t *type, int64_t value)
{
    if (!type)
        return NULL;
    switch (type->kind) {
    case ANVIL_TYPE_I8:
        return anvil_const_i8(ctx, (int8_t)value);
    case ANVIL_TYPE_I16:
        return anvil_const_i16(ctx, (int16_t)value);
    case ANVIL_TYPE_I32:
        return anvil_const_i32(ctx, (int32_t)value);
    case ANVIL_TYPE_I64:
        return anvil_const_i64(ctx, value);
    case ANVIL_TYPE_U8:
        return anvil_const_u8(ctx, (uint8_t)value);
    case ANVIL_TYPE_U16:
        return anvil_const_u16(ctx, (uint16_t)value);
    case ANVIL_TYPE_U32:
        return anvil_const_u32(ctx, (uint32_t)value);
    case ANVIL_TYPE_U64:
        return anvil_const_u64(ctx, (uint64_t)value);
    default:
        return NULL;
    }
}

/* ============================================================================
 * Internal utility functions
 * ============================================================================ */

/* String buffer */
void anvil_strbuf_init(anvil_strbuf_t *sb);
void anvil_strbuf_destroy(anvil_strbuf_t *sb);
void anvil_strbuf_append(anvil_strbuf_t *sb, const char *str);
#if defined(__GNUC__) || defined(__clang__)
#define ANVIL_PRINTF_LIKE(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#else
#define ANVIL_PRINTF_LIKE(fmt_index, first_arg)
#endif
void anvil_strbuf_appendf(anvil_strbuf_t *sb, const char *fmt, ...) ANVIL_PRINTF_LIKE(2, 3);
void anvil_strbuf_vappendf(anvil_strbuf_t *sb, const char *fmt, va_list args) ANVIL_PRINTF_LIKE(2, 0);

/* Formats a diagnostic into `error` (when given) and returns false, for
 * verifiers and legalizers that report through a caller buffer. */
bool anvil_format_failure(char *error, size_t error_len, const char *fmt, ...) ANVIL_PRINTF_LIKE(3, 4);

/* Whether floating loads, stores and register copies keep every bit
 * pattern on the context's CPU (anvil_arch_info_t.exact_float_features and
 * inexact_float_features). */
static inline bool anvil_ctx_float_copies_exact(anvil_ctx_t *ctx, const anvil_arch_info_t *arch)
{
    return arch && anvil_ctx_has_feature(ctx, arch->exact_float_features) && !(anvil_ctx_get_cpu_features(ctx) & arch->inexact_float_features);
}

/* `value` rounded up to a multiple of `align` (a power of two; 0 and 1
 * leave it as it is), in 64 bits and in an int. */
static inline int64_t anvil_align_int64(int64_t value, int64_t align)
{
    return align > 1 ? (value + (align - 1)) & ~(align - 1) : value;
}

static inline int anvil_align_int(int value, int align)
{
    return (int)anvil_align_int64(value, align);
}

/* `value` plus `bytes` (both at least 0), rounded up as anvil_align_int;
 * false when the sum or its rounding would pass INT_MAX, checked before
 * either is made: a frame's sizes and offsets are ints. */
static inline bool anvil_add_align_int(int value, int bytes, int align, int *sum)
{
    int slack = align > 1 ? align - 1 : 0;
    if (value < 0 || bytes < 0 || value > INT_MAX - bytes || value + bytes > INT_MAX - slack)
        return false;
    *sum = anvil_align_int(value + bytes, align);
    return true;
}

/* `key` with every bit spread over the result (a Fibonacci multiply, its
 * high half folded into the low), for the library's hash tables, which
 * index by the low bits. Fold several words by mixing each into the
 * previous result: anvil_hash_mix64(anvil_hash_mix64(a) ^ b). Tables are
 * only looked up: no output follows the order of their slots. */
static inline uint64_t anvil_hash_mix64(uint64_t key)
{
    uint64_t mixed = key * UINT64_C(0x9E3779B97F4A7C15);
    return mixed ^ mixed >> 32;
}

/* The 64-bit FNV-1a hash of `length` bytes, for keys that are names: the
 * library's name tables and the names a printer derives from one. */
static inline uint64_t anvil_hash_bytes(const void *data, size_t length)
{
    const unsigned char *bytes = data;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++)
        hash = (hash ^ bytes[i]) * UINT64_C(1099511628211);
    return hash;
}

/* The whole bytes a MachineIR value or slot of `size_bits` bits occupies. */
static inline int anvil_mir_size_bytes(uint16_t size_bits)
{
    return (size_bits + 7) / 8;
}

/* Integers `bits` wide, for every pass and lowering: `bits` counts from 0
 * (no bits: an empty mask, the value 0, limits 0) and 64 or more means 64. */

/* The low `bits` bits set. */
static inline uint64_t anvil_opt_width_mask(unsigned bits)
{
    return bits >= 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
}

/* The sign bit of `bits` bits. */
static inline uint64_t anvil_opt_sign_bit(unsigned bits)
{
    return bits ? UINT64_C(1) << ((bits >= 64 ? 64 : bits) - 1) : 0;
}

/* An integer constant's bits, those above its type's width clear (a
 * narrow signed constant holds its value sign-extended). */
static inline uint64_t anvil_const_int_bits(const anvil_value_t *constant)
{
    return constant->data.u & anvil_opt_width_mask(anvil_type_bit_width(constant->type));
}

/* Whether `value` fits a signed 16-bit instruction field (an immediate or a
 * displacement). */
static inline bool anvil_mir_isel_fits_int16(int64_t value)
{
    return value >= INT16_MIN && value <= INT16_MAX;
}

/* Whether `value` fits a signed 32-bit instruction field. */
static inline bool anvil_mir_isel_fits_int32(int64_t value)
{
    return value >= INT32_MIN && value <= INT32_MAX;
}

/* The low `bits` bits of `value` read as a signed number. */
static inline int64_t anvil_opt_sign_extend(uint64_t value, unsigned bits)
{
    uint64_t mask = anvil_opt_width_mask(bits);
    value &= mask;
    if (value & anvil_opt_sign_bit(bits))
        value |= ~mask;
    return (int64_t)value;
}

/* The low `bits` bits of `value` extended, by their sign or with zeros. */
static inline int64_t anvil_opt_extend(uint64_t value, unsigned bits, bool is_signed)
{
    return is_signed ? anvil_opt_sign_extend(value, bits) : (int64_t)(value & anvil_opt_width_mask(bits));
}

/* The least and greatest values of `bits` bits, signed or not (unsigned
 * 64-bit: the greatest is UINT64_MAX's bits). */
static inline void anvil_opt_int_limits(unsigned bits, bool is_unsigned, int64_t *min, int64_t *max)
{
    if (is_unsigned || !bits) {
        *min = 0;
        *max = (int64_t)anvil_opt_width_mask(bits);
        return;
    }
    *min = bits >= 64 ? INT64_MIN : -(INT64_C(1) << (bits - 1));
    *max = bits >= 64 ? INT64_MAX : (INT64_C(1) << (bits - 1)) - 1;
}
/* Fraction bits of a short and a long hexadecimal float (6 and 14 hex
 * digits). */
enum { ANVIL_HFP_SHORT_FRACTION_BITS = 24, ANVIL_HFP_LONG_FRACTION_BITS = 56 };

/* Whether f32 and f64 are IEEE 754 under `format` (ANVIL_FP_HFP_IEEE
 * offers both and uses IEEE), not IBM hexadecimal floating point. */
static inline bool anvil_fp_format_is_ieee(anvil_fp_format_t format)
{
    return format == ANVIL_FP_IEEE754 || format == ANVIL_FP_HFP_IEEE;
}

/* The format a floating constant takes: the target's, IEEE 754 before one
 * is selected. */
static inline anvil_fp_format_t anvil_ctx_constant_fp_format(const anvil_ctx_t *ctx)
{
    return ctx && ctx->target_configured ? ctx->fp_format : ANVIL_FP_IEEE754;
}

/* `value` as IBM hexadecimal floating point of `size` bytes (4: short, a
 * 24-bit fraction; 8: long, 56 bits), rounded to nearest (ties away from
 * zero), a magnitude below the smallest the true zero; false for a NaN, an
 * infinity or a magnitude past the largest. */
bool anvil_fp_hfp_bits(double value, size_t size, uint64_t *bits);
/* The HFP image of `value` for a constant of code or data, the one rule of
 * the printers and anvil_ctx_encode_float: anvil_fp_hfp_bits's, or for a
 * value HFP cannot hold the largest magnitude of its sign (a NaN's
 * positive); anvil_ctx_float_fits tells a front end which values. */
uint64_t anvil_fp_hfp_constant_bits(double value, size_t size);
/* `value` as IEEE 754 binary32 (`size` 4, rounded to it) or binary64 bits. */
uint64_t anvil_fp_ieee_bits(double value, size_t size);
/* The value IEEE 754 binary32 (`size` 4: the low 32 of `bits`) or binary64
 * bits hold. */
double anvil_fp_ieee_value(uint64_t bits, size_t size);
/* The value HFP short (`size` 4) or long bits hold: exact unless a long
 * fraction has more significant bits than a double, then rounded to it. */
double anvil_fp_hfp_value(uint64_t bits, size_t size);
/* A constant's image in `format` (the one rule of the lowering, the
 * printers and anvil_ctx_encode_float: IEEE's, or HFP's constant bits),
 * and the value an image holds. */
uint64_t anvil_fp_format_bits(anvil_fp_format_t format, double value, size_t size);
double anvil_fp_format_value(anvil_fp_format_t format, uint64_t bits, size_t size);

/* The decimal encodings' sign nibbles and zones (doc/IR.md, "Decimal
 * types"): packed C plus, D minus (B too), F unsigned; IBM zoned the digit
 * zone F, the last zone the sign; ASCII zoned the zone 3, the last one 7 for
 * minus. */
enum {
    ANVIL_DECIMAL_SIGN_PLUS = 0xC,
    ANVIL_DECIMAL_SIGN_MINUS = 0xD,
    ANVIL_DECIMAL_SIGN_MINUS_ALTERNATE = 0xB,
    ANVIL_DECIMAL_SIGN_UNSIGNED = 0xF,
    ANVIL_DECIMAL_IBM_ZONE = 0xF,
    ANVIL_DECIMAL_ASCII_ZONE = 0x3,
    ANVIL_DECIMAL_ASCII_MINUS_ZONE = 0x7,
    ANVIL_DECIMAL_NIBBLE_BITS = 4,
    /* The zero digit's byte in each zoned encoding. */
    ANVIL_DECIMAL_IBM_ZERO = ANVIL_DECIMAL_IBM_ZONE << ANVIL_DECIMAL_NIBBLE_BITS,
    ANVIL_DECIMAL_ASCII_ZERO = ANVIL_DECIMAL_ASCII_ZONE << ANVIL_DECIMAL_NIBBLE_BITS
};

/* The bytes a decimal of `precision` digits takes in `encoding`. */
static inline size_t anvil_decimal_storage_bytes(anvil_decimal_encoding_t encoding, unsigned precision)
{
    return encoding == ANVIL_DECIMAL_PACKED ? ((size_t)precision + 2) / 2 : precision;
}

/* The bytes of decimal literal `literal` (valid for `type`) as `type`
 * stores it: type->size bytes into `out`. */
bool anvil_decimal_constant_bytes(const anvil_type_t *type, const char *literal, unsigned char *out);

/* A decimal type as the run-time routines and the decimal operations take
 * it (doc/IR.md, "Decimal arithmetic"): precision in bits 0-7, scale in bits
 * 8-15, the encoding in bits 16-23, bit 24 for a signed decimal. */
enum {
    ANVIL_DECIMAL_DESC_SCALE_SHIFT = 8,
    ANVIL_DECIMAL_DESC_ENCODING_SHIFT = 16,
    ANVIL_DECIMAL_DESC_FIELD_MASK = 0xFF,
    ANVIL_DECIMAL_DESC_SIGNED = 1u << 24,
    /* The most digits an operand of a decimal operation has (a packed field of 16 bytes), and of one converted to or
     * from a 64-bit integer. */
    ANVIL_DECIMAL_OPERATION_DIGITS = 31,
    ANVIL_DECIMAL_INTEGER_DIGITS = 18
};
uint32_t anvil_decimal_descriptor(const anvil_type_t *type);

/* The run-time routines' names (anvil_decimal_routine_t), which the builder
 * calls and a target with decimal instructions may do in them instead. */
extern const char *const anvil_decimal_routine_names[ANVIL_DECIMAL_ROUTINES];
/* The decimal operands a routine takes, each an address and a descriptor
 * argument in this order (then the integer of from_int): the receiver and
 * two operands for the arithmetic, the receiver and the source for a move,
 * two for a comparison, one for a conversion. */
static inline unsigned anvil_decimal_operand_count(anvil_decimal_routine_t routine)
{
    switch (routine) {
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB:
    case ANVIL_DECIMAL_MUL:
    case ANVIL_DECIMAL_DIV:
        return 3;
    case ANVIL_DECIMAL_MOVE:
    case ANVIL_DECIMAL_COMPARE:
        return 2;
    default:
        return 1;
    }
}
/* The routine `name` names, or ANVIL_DECIMAL_ROUTINES for any other name. */
anvil_decimal_routine_t anvil_decimal_routine_of(const char *name);
/* The operand a run-time routine's descriptor argument names (anvil_decimal_descriptor). */
static inline anvil_decimal_operand_t anvil_decimal_operand_of(uint32_t descriptor)
{
    anvil_decimal_operand_t operand = {
        descriptor & ANVIL_DECIMAL_DESC_FIELD_MASK,
        descriptor >> ANVIL_DECIMAL_DESC_SCALE_SHIFT & ANVIL_DECIMAL_DESC_FIELD_MASK,
        (anvil_decimal_encoding_t)(descriptor >> ANVIL_DECIMAL_DESC_ENCODING_SHIFT & ANVIL_DECIMAL_DESC_FIELD_MASK),
        (descriptor & ANVIL_DECIMAL_DESC_SIGNED) != 0,
    };
    return operand;
}
/* The bytes an operand takes in storage. */
static inline unsigned anvil_decimal_operand_bytes(anvil_decimal_operand_t operand)
{
    return (unsigned)anvil_decimal_storage_bytes(operand.encoding, operand.precision);
}
static inline unsigned anvil_decimal_larger(unsigned a, unsigned b)
{
    return a > b ? a : b;
}
/* The digits of `operand` aligned to `scale` (not below its own): zeros appended for the scale's digits. */
static inline unsigned anvil_decimal_aligned_digits(anvil_decimal_operand_t operand, unsigned scale)
{
    return operand.precision + scale - operand.scale;
}
/* A comparison of operands[0] with operands[1]: both aligned to the larger scale within `digits`. */
static inline bool anvil_decimal_compare_fits(const anvil_decimal_operand_t *operands, unsigned digits)
{
    unsigned scale = anvil_decimal_larger(operands[0].scale, operands[1].scale);
    return anvil_decimal_aligned_digits(operands[0], scale) <= digits && anvil_decimal_aligned_digits(operands[1], scale) <= digits;
}
/* The operands' types of `call`, a call of `routine` (its arguments each operand's address and descriptor, then
 * the integer of from_int); false when a descriptor is not a constant. */
bool anvil_decimal_call_operands(const anvil_instr_t *call, anvil_decimal_routine_t routine, anvil_decimal_operand_t *operands);

/* Whether code must take `symbol`'s address from the global offset table
 * (and call it through the PLT) under the context's relocation model: in a
 * shared object every symbol another module could preempt (not internal),
 * in a position-independent executable every symbol it does not define (or
 * defines weakly). Globals and functions only; local labels never. */
bool anvil_symbol_uses_got(anvil_ctx_t *ctx, const anvil_value_t *symbol);
/* Whether the module being compiled defines `symbol` (a global or function)
 * and the program uses that definition: internal or external, not weak or
 * common (another object may replace those at link time), and not
 * preemptible under the context's relocation model (anvil_symbol_uses_got),
 * so it lands in the same linked module as the code referring to it. */
bool anvil_symbol_binds_locally(anvil_ctx_t *ctx, const anvil_value_t *symbol);
void anvil_strbuf_append_char(anvil_strbuf_t *sb, char c);
char *anvil_strbuf_detach(anvil_strbuf_t *sb, size_t *len);

/* Value creation */
anvil_value_t *anvil_value_create(anvil_ctx_t *ctx, anvil_val_kind_t kind,
                                   anvil_type_t *type, const char *name);
void anvil_value_free_all(anvil_ctx_t *ctx);
typedef enum {
    ANVIL_CONST_DAG_INVALID = 0,
    ANVIL_CONST_DAG_VALID = 1,
    ANVIL_CONST_DAG_NOMEM = -1
} anvil_const_dag_status_t;
anvil_const_dag_status_t
anvil_value_check_constant_dag(const anvil_value_t *value, anvil_ctx_t *ctx);
anvil_const_dag_status_t anvil_value_check_constant_dag_for_module(
    const anvil_value_t *value, anvil_ctx_t *ctx,
    const anvil_module_t *module);
bool anvil_value_is_constant_dag(const anvil_value_t *value,
                                 anvil_ctx_t *ctx);
/* The check anvil_global_set_initializer makes of `init` for a global of
 * `type` in `module` (the context's error set when it fails), for a pass
 * that checks before it creates the global; anvil_global_install_initializer
 * then gives a definition that passed it its initializer, which cannot
 * fail. */
bool anvil_global_initializer_valid(const anvil_module_t *module, const anvil_type_t *type, const anvil_value_t *init);
void anvil_global_install_initializer(anvil_value_t *global, anvil_value_t *init);

/* Before lowering `func`: every ABS its target does not price (the scalar
 * shape for a scalar, the lane shape for a vector) becomes (x ^ s) - s, s
 * the sign mask of x, from operations it lowers.  False on allocation
 * failure, or for lanes with no priced sign mask, XOR or SUB. */
bool anvil_ir_legalize_operations(anvil_func_t *func);

/* Instruction creation */
anvil_instr_t *anvil_instr_create(anvil_ctx_t *ctx, anvil_op_t op,
                                   anvil_type_t *type, const char *name);
bool anvil_instr_add_operand(anvil_instr_t *instr, anvil_value_t *val);
bool anvil_instr_reserve_operands(anvil_instr_t *instr, size_t total);
bool anvil_instr_add_operands(anvil_instr_t *instr,
                              anvil_value_t *const *values,
                              size_t count);
bool anvil_instr_insert(anvil_ctx_t *ctx, anvil_instr_t *instr);
void anvil_instr_discard_new(anvil_ctx_t *ctx, anvil_instr_t *instr);
/* Copies an instruction's non-operand attributes (predicate, convention,
 * memory and atomic info, aux type, call-site argument attributes, source
 * location, branch weights). */
bool anvil_instr_copy_attributes(anvil_instr_t *copy, const anvil_instr_t *original);
/* The successors of a BR, BR_COND or SWITCH (0 for any other
 * instruction): the true block or the default, then the false block or
 * the cases in order. */
size_t anvil_terminator_successor_count(const anvil_instr_t *terminator);
/* The weights of `terminator`'s successors (anvil_block_set_branch_weights),
 * anvil_terminator_successor_count of them, or NULL when it has none. */
const uint32_t *anvil_branch_weights(const anvil_instr_t *terminator);
/* Sets the weights (count successors; false without memory, which `ctx`
 * records when given: the terminator keeps what it had). */
bool anvil_branch_set_weights(anvil_ctx_t *ctx, anvil_instr_t *terminator, const uint32_t *weights, size_t count);
/* Forgets them: a pass that changes what a terminator branches to, other
 * than retargeting a successor in place, calls this. */
void anvil_branch_drop_weights(anvil_instr_t *terminator);
/* Whether `terminator` can carry weights (a conditional branch or a switch). */
bool anvil_branch_weighable(const anvil_instr_t *terminator);
/* Swaps a BR_COND's true and false successors with their weights (the
 * caller inverts the condition). */
void anvil_branch_swap_targets(anvil_instr_t *branch);
/* No flag, or one on an integer ADD/SUB/MUL or TRUNC. */
bool anvil_instr_no_wrap_valid(const anvil_instr_t *instr);
/* Attribute of a call's argument `index`: the callee type's for declared
 * parameters, the call site's for unnamed (variadic) arguments. */
anvil_param_attr_t anvil_call_arg_attr(const anvil_instr_t *call, const anvil_type_t *fn_type, size_t index);
/* Whether every argument of `call` is a plain value (no aggregate by value,
 * no result pointer): what a call reusing the caller's frame passes. */
bool anvil_call_args_plain(const anvil_instr_t *call);
void anvil_ir_free_all(anvil_ctx_t *ctx);
void anvil_func_free_all(anvil_ctx_t *ctx);

/* Source locations (debug_info.c). */
#define ANVIL_DEBUG_NO_LOC ((anvil_debug_loc_t){0, 0, 0})

static inline bool anvil_debug_loc_known(anvil_debug_loc_t loc)
{
    return loc.file != 0;
}

static inline bool anvil_debug_loc_equal(anvil_debug_loc_t a, anvil_debug_loc_t b)
{
    return a.file == b.file && a.line == b.line && a.column == b.column;
}

/* Whether `loc` is no location or names a file of `mod`'s table. */
bool anvil_debug_loc_valid(const anvil_module_t *mod, anvil_debug_loc_t loc);
/* The builder's location, cleared while the optimizer or code generation
 * run (they create instructions from others, not from the cursor);
 * anvil_debug_loc_resume gives back what anvil_debug_loc_suspend returned. */
anvil_debug_loc_t anvil_debug_loc_suspend(anvil_ctx_t *ctx);
void anvil_debug_loc_resume(anvil_ctx_t *ctx, anvil_debug_loc_t saved);
void anvil_module_free_debug_info(anvil_module_t *mod);

void *anvil_ctx_malloc(anvil_ctx_t *ctx, size_t size);
void *anvil_ctx_calloc(anvil_ctx_t *ctx, size_t count, size_t size);
void *anvil_ctx_realloc(anvil_ctx_t *ctx, void *ptr, size_t size);
char *anvil_ctx_strdup(anvil_ctx_t *ctx, const char *str);
void anvil_test_fail_alloc_after(anvil_ctx_t *ctx, size_t successes);
void anvil_test_disable_alloc_fail(anvil_ctx_t *ctx);
/* Tests only: anvil_ctx_get_arch_info answers `bytes` (a power of two) for
 * aligned_access_bytes whatever the target and CPU, so that the lowerings it
 * shapes run at alignments no target needs yet; 0 restores the descriptor's. */
void anvil_test_set_aligned_access_bytes(anvil_ctx_t *ctx, uint8_t bytes);
/* The same for a MachineIR function's passes (those allocating through
 * anvil_mir_calloc and anvil_mir_realloc: the flag-reader gathering, the
 * scheduler and its driver, the block placement, the verifier's register
 * checks). */
struct anvil_mir_func;
void anvil_mir_test_fail_alloc_after(struct anvil_mir_func *func, size_t successes);
void anvil_mir_test_disable_alloc_fail(struct anvil_mir_func *func);
/* calloc and realloc for the MachineIR passes: NULL once the function's
 * own countdown runs out, or the countdown it shares (the context's,
 * shared by the lowering, so anvil_test_fail_alloc_after reaches them; a
 * lowered function is therefore destroyed before its context).  A failure
 * records no error in the context: code generation reports
 * ANVIL_ERR_CODEGEN.  The countdown is test state, not the function's
 * content, so analyses reading a function as const allocate through them
 * too. */
void *anvil_mir_calloc(const struct anvil_mir_func *func, size_t count, size_t size);
void *anvil_mir_realloc(const struct anvil_mir_func *func, void *ptr, size_t size);
void anvil_mir_func_share_alloc_fail(struct anvil_mir_func *func, anvil_alloc_fail_t *shared);

/* Type utilities */
void anvil_type_init_sizes(anvil_ctx_t *ctx);
void anvil_ctx_freeze_target(anvil_ctx_t *ctx);
anvil_type_t *anvil_type_create(anvil_ctx_t *ctx, anvil_type_kind_t kind);
/* The integer type of `bits` (8, 16, 32 or 64) bits, signed or not; NULL for another width. */
anvil_type_t *anvil_type_int_of_width(anvil_ctx_t *ctx, unsigned bits, bool is_signed);
void anvil_type_free(anvil_type_t *type);
bool anvil_sem_binary_types(anvil_op_t op, const anvil_type_t *lhs,
                            const anvil_type_t *rhs,
                            const anvil_type_t *result);
bool anvil_sem_mask_of(const anvil_type_t *mask, const anvil_type_t *vector);
bool anvil_sem_reduce_types(anvil_op_t op, const anvil_type_t *vector, const anvil_type_t *result);
bool anvil_sem_fma_types(const anvil_type_t *a, const anvil_type_t *b, const anvil_type_t *c, const anvil_type_t *result);
bool anvil_sem_accumulate_types(anvil_op_t op, const anvil_type_t *acc, const anvil_type_t *lanes, const anvil_type_t *result);
/* Whether `op` sums narrower lanes into an accumulator's (ACCUM_*), their
 * products (DOT_*), or either (the lanes in operand 1). */
bool anvil_op_is_accumulate(anvil_op_t op);
bool anvil_op_is_dot(anvil_op_t op);
bool anvil_op_accumulates_lanes(anvil_op_t op);
bool anvil_sem_dot_types(anvil_op_t op, const anvil_type_t *acc, const anvil_type_t *a, const anvil_type_t *b, const anvil_type_t *result);
/* A masked access of `vector` through `pointer` (to that vector) under
 * `control`: a 32- or 64-bit integer lane count or the vector's lane mask. */
bool anvil_sem_masked_access_types(const anvil_value_t *pointer, const anvil_type_t *vector, const anvil_type_t *control);
bool anvil_sem_select_types(const anvil_type_t *cond, const anvil_type_t *then_type, const anvil_type_t *else_type,
                            const anvil_type_t *result);
bool anvil_sem_shift_types(const anvil_type_t *value, const anvil_type_t *amount, const anvil_type_t *result);
bool anvil_sem_unary_types(anvil_op_t op, const anvil_type_t *operand,
                           const anvil_type_t *result);
bool anvil_sem_cmp_types(anvil_op_t op, const anvil_type_t *lhs,
                         const anvil_type_t *rhs,
                         const anvil_type_t *result);
bool anvil_sem_cast_types(anvil_op_t op, const anvil_type_t *source,
                          const anvil_type_t *result);
/* WIDEN_LOW/HIGH of `source` into `result`, NARROW of `low` and `high`
 * into `result`, each lane converted by `cast` (anvil_build_widen,
 * anvil_build_narrow). */
bool anvil_sem_widen_types(anvil_op_t cast, const anvil_type_t *source, const anvil_type_t *result);
bool anvil_sem_narrow_types(anvil_op_t cast, const anvil_type_t *low, const anvil_type_t *high, const anvil_type_t *result);
bool anvil_sem_bool_type(const anvil_type_t *type);
/* i8*: what va_start and stack_save define and stack_restore reads. */
bool anvil_sem_byte_pointer(const anvil_type_t *type);
bool anvil_sem_type_is_sized(const anvil_type_t *type);
anvil_type_t *anvil_sem_memory_object_type(const anvil_value_t *value);
/* A data global is a memory object: its value names its storage, so it is
 * an operand only where an address is read (load/store/atomic pointer, GEP
 * base).  Its address as a first-class pointer comes from a GEP. */
bool anvil_sem_operand_is_address(anvil_op_t op, size_t index);
bool anvil_sem_global_operand_allowed(const anvil_value_t *value, anvil_op_t op, size_t index);
/* Whether block memory operation `op` takes these operands (a pointer or
 * a data global for each pointer, an 8-bit integer as a fill's value, an
 * integer size) and alignments (0 or a power of two; none for a fill's
 * value): the builder's and the verifier's one rule. */
bool anvil_sem_mem_op_valid(anvil_op_t op, const anvil_value_t *dst, const anvil_value_t *src, const anvil_value_t *size, size_t dst_align,
                            size_t src_align);
anvil_type_t *anvil_sem_callee_func_type(const anvil_value_t *callee);
/* The target's convention for internal functions called only directly
 * (anvil_backend_ops_t.local_call_convention), ANVIL_CC_DEFAULT if none. */
anvil_cc_t anvil_ctx_local_call_convention(anvil_ctx_t *ctx);
/* anvil_backend_ops_t.indexed_displacement for the context's target. */
bool anvil_ctx_indexed_displacement(anvil_ctx_t *ctx, int64_t displacement, size_t access_bytes);
/* anvil_backend_ops_t.shift_subtract_multiplies for the context's CPU. */
bool anvil_ctx_shift_subtract_multiplies(anvil_ctx_t *ctx);
/* The price of a division a target computes in a run-time routine (a call
 * and a loop of word steps): one wider than the registers, or one the
 * target has no instruction for. */
#define ANVIL_RUNTIME_DIVISION_COST 80u
/* anvil_backend_ops_t.division_cost for the context's target; a division
 * wider than the registers (anvil_arch_info_t.word_size) costs
 * ANVIL_RUNTIME_DIVISION_COST (0: not known). */
unsigned anvil_ctx_division_cost(anvil_ctx_t *ctx, anvil_op_t operation, anvil_type_t *type);
/* What a remainder adds to its quotient on a target whose division yields
 * the quotient alone: the quotient multiplied back and subtracted from the
 * dividend (a multiply-subtract, or a multiply and a subtract). */
#define ANVIL_MULTIPLY_BACK_COST 3u
/* The division_cost of `operation` (SDIV, UDIV, SMOD, UMOD) on such a
 * target, its quotient costing `quotient`. */
unsigned anvil_division_cost_multiplying_back(anvil_op_t operation, unsigned quotient);
/* anvil_backend_ops_t.select_spreads_constant_adds for the context's CPU. */
bool anvil_ctx_select_spreads_constant_adds(anvil_ctx_t *ctx);
/* anvil_backend_ops_t.select_branchless for the context's CPU, of a
 * select of `type` in `func` (NULL: by the context's settings): `query`'s
 * kind is set from the type (an integer or pointer, a float or double,
 * else ANVIL_SELECT_OTHER, which never is) and its FP environment setting
 * from the function. */
bool anvil_ctx_select_branchless(anvil_ctx_t *ctx, anvil_type_t *type, const anvil_func_t *func, const anvil_select_query_t *query);
/* anvil_backend_ops_t.compare_immediate for the context's CPU. */
bool anvil_ctx_compare_immediate(anvil_ctx_t *ctx, int64_t value, unsigned bits, bool is_unsigned);
/* The scheduling model code generation schedules the context's functions
 * by (anvil_ctx_set_scheduling, the optimization level and the CPU model's
 * anvil_cpu_sched_model), NULL for none. */
const anvil_sched_model_t *anvil_ctx_schedule_model(anvil_ctx_t *ctx);
/* anvil_backend_ops_t.aggregate_register_parts for the context's target:
 * 0 without one, or when the parts it gives do not tile the object with
 * parts of the sizes that hook allows. */
size_t anvil_ctx_aggregate_register_parts(anvil_ctx_t *ctx, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS]);
/* anvil_backend_ops_t.operation_immediate for the context's CPU. */
bool anvil_ctx_operation_immediate(anvil_ctx_t *ctx, anvil_op_t op, int64_t value, unsigned bits);
/* anvil_backend_ops_t.register_count for the context's CPU (0 without a
 * target). */
unsigned anvil_ctx_register_count(anvil_ctx_t *ctx, anvil_register_file_t file);
/* Takes `func` out of `mod` (its list and symbol table); the context still
 * owns and frees it.  For a function nothing in the module refers to. */
bool anvil_module_unlink_func(anvil_module_t *mod, anvil_func_t *func);
/* Takes `block` out of `func`'s block list (the context still owns it).
 * Callers first drop the PHI entries naming it. */
void anvil_func_unlink_block(anvil_func_t *func, anvil_block_t *block);
/* Gives `copy`, a block cloned from `original` (inlining, complete
 * unrolling), the marks the passes leave on blocks: cold, vectorized,
 * unrolled and a vector loop's remainder (remainder_bytes and
 * remainder_trips; remainder_checked lives only while the vectorizer
 * runs). */
void anvil_block_copy_marks(anvil_block_t *copy, const anvil_block_t *original);
/* Whether a call in return position may reuse the frame of `func`: tail calls
 * are enabled for it (anvil_func_set_tail_calls), it is defined and not
 * variadic, takes no by-value or result-pointer parameters (they may lie in
 * the frame's argument area) and has no stack object or va_start a callee
 * could still reach, nor a stack_restore: a restore moves the stack
 * pointer, and a jump to the callee needs it where the prologue left it
 * (sibling_call_regression's `restores`, every target with sibling calls). */
bool anvil_func_frame_reusable(const anvil_func_t *func);
/* Whether code generation makes sibling calls in `func`: from
 * ANVIL_OPT_BASIC, under an ABI that has them (anvil_backend_ops_t
 * sibling_calls), where its frame is reusable. */
bool anvil_func_makes_sibling_calls(const anvil_func_t *func);
/* Whether the effects of `func`'s FP operations on the floating-point
 * environment may be ignored: it does not read the environment
 * (anvil_func_set_fp_environment_access) and its arithmetic cannot trap
 * there: binary FP, whose traps the default environment masks, not
 * hexadecimal FP, whose exponent overflow interrupts whatever the program
 * masks. */
bool anvil_func_fp_environment_free(const anvil_func_t *func);
/* Whether `func` computes in hexadecimal FP (its context's format). */
bool anvil_func_fp_hexadecimal(const anvil_func_t *func);
bool anvil_cc_resolve(const anvil_ctx_t *ctx, anvil_cc_t requested,
                      anvil_cc_t *effective);
/* The numbers of anvil_abi_t and anvil_cc_t values, for range checks: the
 * last enumerator plus one, kept out of the public enums so that a user's
 * switch over them needs no case for a count. */
#define ANVIL_ABI_COUNT ((unsigned)ANVIL_ABI_MVS_OS + 1u)
#define ANVIL_CC_COUNT ((unsigned)ANVIL_CC_MVS_OS_REF + 1u)
typedef enum {
    ANVIL_GEP_STEP_SCALE,
    ANVIL_GEP_STEP_FIELD_OFFSET
} anvil_gep_step_kind_t;
typedef struct {
    anvil_gep_step_kind_t kind;
    size_t amount; /* byte scale or fixed byte offset */
    anvil_type_t *result_type;
} anvil_gep_step_t;
/* Analyze one formal GEP index. index_ordinal zero is the pointer step over
 * source elements; later steps descend arrays or structs. */
bool anvil_gep_analyze_step(anvil_type_t **current,
                            const anvil_value_t *index,
                            size_t index_ordinal,
                            anvil_gep_step_t *step);
bool anvil_gep_const_step_offset(const anvil_gep_step_t *step,
                                 const anvil_value_t *index,
                                 int64_t *offset);
bool anvil_gep_accumulate_offset(int64_t *total, int64_t step_offset);
bool anvil_module_symbol_prepare(anvil_module_t *mod, size_t additional);
void anvil_module_symbol_register(anvil_module_t *mod, anvil_value_t *value);
bool anvil_symbol_linkage_compatible(anvil_linkage_t existing,
                                     bool existing_is_declaration,
                                     anvil_linkage_t incoming,
                                     bool incoming_is_declaration,
                                     bool is_function);

/* CPU catalogue (implemented in cpu_table.c) */
void anvil_update_cpu_features(anvil_ctx_t *ctx);
const void *anvil_cpu_table_find(anvil_cpu_model_t model);
const char *anvil_cpu_table_info_name(const void *opaque);
anvil_arch_t anvil_cpu_table_info_arch(const void *opaque);
/* Whether a model of `model_arch` runs code for `arch` (same architecture,
 * or a narrower / other-endian mode of the same family). */
bool anvil_cpu_arch_runs(anvil_arch_t model_arch, anvil_arch_t arch);
/* One feature of an architecture family: its name, the features its
 * instructions build on (enabling it enables them, removing one of them
 * removes it), the name under which the target's assembler must be told
 * of the extension before it takes its instructions (NULL: none), whether
 * the target's printer emits such instructions (the module then announces
 * the extension), the architectures of the family that have it (a mask
 * of 1 << anvil_arch_t; 0: all of them), and whether it is those modes
 * themselves (64-bit mode: every CPU running them has it, and it is never
 * disabled there). */
typedef struct {
    const char *name;
    anvil_cpu_features_t feature;
    anvil_cpu_features_t needs;
    const char *assembler_extension;
    bool printed;
    unsigned archs;
    bool mode;
} anvil_cpu_feature_info_t;
/* The features of the family `arch` belongs to, ended by a NULL name (NULL:
 * a family without features). */
const anvil_cpu_feature_info_t *anvil_cpu_feature_table(anvil_arch_t arch);
/* `features` with every feature they need, and with every feature that
 * needs one of them, in the family of `arch`. */
anvil_cpu_features_t anvil_cpu_features_needed(anvil_arch_t arch, anvil_cpu_features_t features);
anvil_cpu_features_t anvil_cpu_features_dependent(anvil_arch_t arch, anvil_cpu_features_t features);
/* What loop control costs on a CPU model, the inputs of the unroll policy
 * (anvil_opt_unroll_policy): the micro-ops a loop may hold and still be
 * replayed by the front end without fetching and decoding it again (its
 * loop buffer; 0: none), and the issue slots a correctly predicted taken
 * branch leaves empty (the cycles it idles the front end times the issue
 * width). */
typedef struct {
    uint16_t loop_buffer;
    uint8_t taken_branch;
} anvil_cpu_loop_costs_t;
/* The loop costs of `model` (an unknown one: those of no model). */
anvil_cpu_loop_costs_t anvil_cpu_loop_costs(anvil_cpu_model_t model);
/* The mode features of `arch` (anvil_cpu_feature_info_t.mode) with what
 * they need: none of them may be disabled in it. */
anvil_cpu_features_t anvil_cpu_mode_features(anvil_arch_t arch);

/* Whether an object of `type` may be aligned to `align` (0: its own): a
 * power of two at least the type's alignment. */
bool anvil_alignment_fits(size_t align, const anvil_type_t *type);
/* Whether `align` is 0 (none given) or a power of two. */
bool anvil_alignment_valid(size_t align);
/* The alignment an object of `type` asked to `align` (0: none) takes: the
 * larger of the two. */
size_t anvil_object_alignment(const anvil_type_t *type, size_t align);

/* Whether `c` may stand in an assembler symbol: a letter or '_' `first`
 * (assemblers give a leading '$' or '.' meanings of their own, an immediate
 * operand or a local label), then digits, '.' and '$' too.  The characters of a function
 * or global name, and of the labels printers derive from block names. */
bool anvil_symbol_char(char c, bool first);
/* Whether `name` is made of those characters and of well-formed UTF-8
 * characters of U+0080 and above (anywhere, the first place included;
 * GNU printers quote such names, anvil_obj_quote_extended_names);
 * otherwise sets the context's error, naming the symbol as `what`
 * ("Function", "Global"). */
bool anvil_symbol_name_check(anvil_ctx_t *ctx, const char *what, const char *name);

/* Error handling */
void anvil_set_error(anvil_ctx_t *ctx, anvil_error_t err, const char *fmt, ...) ANVIL_PRINTF_LIKE(3, 4);
/* Sets the error to the message, followed by the cause an error recorded
 * since anvil_ctx_clear_error gave ("...: cause"), which it keeps. */
void anvil_set_error_with_cause(anvil_ctx_t *ctx, anvil_error_t err, const char *fmt, ...) ANVIL_PRINTF_LIKE(3, 4);

/* ============================================================================
 * Backend registration
 * ============================================================================ */

/* Built-in backends */
extern const anvil_backend_ops_t anvil_backend_x86;
extern const anvil_backend_ops_t anvil_backend_x86_64;
extern const anvil_backend_ops_t anvil_backend_s370;
extern const anvil_backend_ops_t anvil_backend_s370_xa;
extern const anvil_backend_ops_t anvil_backend_s390;
extern const anvil_backend_ops_t anvil_backend_zarch;
extern const anvil_backend_ops_t anvil_backend_ppc32;
extern const anvil_backend_ops_t anvil_backend_ppc64;
extern const anvil_backend_ops_t anvil_backend_ppc64le;
extern const anvil_backend_ops_t anvil_backend_m68k;
extern const anvil_backend_ops_t anvil_backend_arm64;

/* Initialize all built-in backends */
void anvil_init_backends(void);

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_INTERNAL_H */
