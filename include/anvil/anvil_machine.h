/*
 * ANVIL - Machine IR and register allocation infrastructure.
 *
 * This layer is target-independent backend infrastructure. Backends can lower
 * ANVIL IR into MachineIR, run allocation, then emit target assembly from the
 * allocated machine operations.
 */

#ifndef ANVIL_MACHINE_H
#define ANVIL_MACHINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "anvil.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t anvil_mir_vreg_t;
typedef uint32_t anvil_mir_block_t;

#define ANVIL_MIR_NO_VREG UINT32_MAX
#define ANVIL_MIR_NO_BLOCK UINT32_MAX

typedef enum {
    ANVIL_MIR_REG_GPR = 0,
    ANVIL_MIR_REG_FPR,
    ANVIL_MIR_REG_FLAGS,
    ANVIL_MIR_REG_SPECIAL,
    /* Vector registers in a file of their own (one sharing storage with
     * FP registers declares the pairs, anvil_regalloc_alias_t); targets
     * whose vectors are the FP registers keep them in FPR. */
    ANVIL_MIR_REG_VECTOR,
    ANVIL_MIR_REG_CLASS_COUNT
} anvil_mir_reg_class_t;

typedef enum {
    ANVIL_MIR_OP_INVALID = 0,
    ANVIL_MIR_OP_MOV,
    ANVIL_MIR_OP_COPY,
    ANVIL_MIR_OP_ADD,
    ANVIL_MIR_OP_SUB,
    ANVIL_MIR_OP_MUL,
    ANVIL_MIR_OP_DIV,
    ANVIL_MIR_OP_SDIV,
    ANVIL_MIR_OP_UDIV,
    ANVIL_MIR_OP_FDIV,
    ANVIL_MIR_OP_SMOD,
    ANVIL_MIR_OP_UMOD,
    ANVIL_MIR_OP_AND,
    ANVIL_MIR_OP_OR,
    ANVIL_MIR_OP_XOR,
    ANVIL_MIR_OP_SHL,
    ANVIL_MIR_OP_SHR,
    ANVIL_MIR_OP_SAR,
    ANVIL_MIR_OP_NEG,
    ANVIL_MIR_OP_NOT,
    ANVIL_MIR_OP_FABS,
    ANVIL_MIR_OP_ZEXT,
    ANVIL_MIR_OP_SEXT,
    ANVIL_MIR_OP_TRUNC,
    ANVIL_MIR_OP_BITCAST,
    ANVIL_MIR_OP_SITOFP,
    ANVIL_MIR_OP_UITOFP,
    ANVIL_MIR_OP_FPTOSI,
    ANVIL_MIR_OP_FPTOUI,
    ANVIL_MIR_OP_FPEXT,
    ANVIL_MIR_OP_FPTRUNC,
    ANVIL_MIR_OP_SELECT,
    ANVIL_MIR_OP_CMP,
    ANVIL_MIR_OP_CMP_EQ,
    ANVIL_MIR_OP_CMP_NE,
    ANVIL_MIR_OP_CMP_LT,
    ANVIL_MIR_OP_CMP_LE,
    ANVIL_MIR_OP_CMP_GT,
    ANVIL_MIR_OP_CMP_GE,
    ANVIL_MIR_OP_CMP_ULT,
    ANVIL_MIR_OP_CMP_ULE,
    ANVIL_MIR_OP_CMP_UGT,
    ANVIL_MIR_OP_CMP_UGE,
    /* Floating comparison. Required immediate is anvil_fcmp_pred_t. */
    ANVIL_MIR_OP_FCMP,
    ANVIL_MIR_OP_SYMBOL_ADDR,
    ANVIL_MIR_OP_LOAD,
    ANVIL_MIR_OP_STORE,
    ANVIL_MIR_OP_FRAME_ADDR,
    ANVIL_MIR_OP_DYN_ALLOCA,
    ANVIL_MIR_OP_INCOMING_STACK_ARG,
    ANVIL_MIR_OP_CALL,
    ANVIL_MIR_OP_CALL_STACK_ARG,
    ANVIL_MIR_OP_RET,
    ANVIL_MIR_OP_BR,
    ANVIL_MIR_OP_BR_COND,
    ANVIL_MIR_OP_SPILL_LOAD,
    ANVIL_MIR_OP_SPILL_STORE,
    /* Semantic no-op that keeps all of its operands live. */
    ANVIL_MIR_OP_KEEPALIVE,
    /* Defines an additional fixed-register result of the preceding call. */
    ANVIL_MIR_OP_CALL_RESULT,
    /* Supplies a value to an additional ABI return register before RET.  The
       source need not be fixed: the target emitter performs the ABI move. */
    ANVIL_MIR_OP_RET_VALUE_PART,
    /* Target varargs cursor; immediate is the number of named ABI arguments. */
    ANVIL_MIR_OP_VA_START,
    ANVIL_MIR_OP_ATOMIC,
    /* A lane-wise vector operation: ir_op is the IR operation (ADD, FMUL,
     * SHL, SPLAT...), imm the lane width in bits.  Vector uses and the def
     * are 128-bit vregs; a scalar use is the broadcast value of SPLAT or a
     * shift count the same in every lane; a reduction (REDUCE_OR) defines a
     * lane-wide scalar. */
    ANVIL_MIR_OP_VECTOR,
    /* An IR operation on single values that the target's operation table
     * covers in its scalar shape (FMA, FSQRT): ir_op is the IR operation,
     * imm the width in bits; the def and every use are vregs of that width
     * and one class. */
    ANVIL_MIR_OP_SCALAR,
    /* A decimal operation (anvil_build_decimal_*) that the target performs
     * in its own decimal instructions instead of calling its run-time
     * routine: imm packs the routine and its operands' decimal types
     * (backend/common/decimal_mir.h); the uses are the operands' addresses
     * in order, then the integer of a conversion from one; the def the
     * result; frame_slot the scratch storage it works in.  It reads and
     * writes memory. */
    ANVIL_MIR_OP_DECIMAL,
    /* The stack pointer as it stands, a pointer (IR stack_save). */
    ANVIL_MIR_OP_STACK_SAVE,
    /* The stack pointer set back to its one use, saved earlier by
     * STACK_SAVE: the dynamic allocations made since are released (IR
     * stack_restore). */
    ANVIL_MIR_OP_STACK_RESTORE
} anvil_mir_opcode_t;

/* Whether the integer or FP operation `op` gives the same result with its
 * two operands swapped (ADD, MUL, AND, OR, XOR). */
bool anvil_mir_op_commutes(anvil_mir_opcode_t op);
/* An integer compare (CMP, CMP_EQ to CMP_UGE), and an integer or FP
 * compare (FCMP too). */
bool anvil_mir_op_is_compare(anvil_mir_opcode_t op);
bool anvil_mir_op_is_any_compare(anvil_mir_opcode_t op);
/* An unsigned integer compare (CMP_ULT to CMP_UGE). */
bool anvil_mir_op_is_unsigned_compare(anvil_mir_opcode_t op);
/* The operand holding the address a LOAD (0) or a STORE (1) accesses;
 * SIZE_MAX for other operations. */
size_t anvil_mir_op_address_operand(anvil_mir_opcode_t op);
/* Whether `op` (of IR operation `ir_op`) may write memory: a store (spill
 * stores and memory updates too), a masked vector store, an atomic, a
 * decimal operation, va_start's cursor, a call or an outgoing stack
 * argument. */
bool anvil_mir_op_writes_memory(anvil_mir_opcode_t op, anvil_op_t ir_op);

typedef struct anvil_mir_func anvil_mir_func_t;

typedef struct {
    anvil_mir_vreg_t dst;
    anvil_mir_vreg_t src;
} anvil_mir_parallel_copy_t;

/* Emit simultaneous virtual-register assignments before register allocation.
 * Destinations must be unique and copies must preserve class/width. Cycles
 * use fresh typed temporaries. Failure leaves instructions/vregs unchanged. */
bool anvil_mir_emit_parallel_copies(anvil_mir_func_t *func, const anvil_mir_parallel_copy_t *copies, size_t count);

typedef struct {
    anvil_mir_reg_class_t reg_class;
    uint16_t size_bits;
    bool is_signed;
    bool is_live_in;
    bool has_fixed_reg;
    int fixed_phys_reg;
    /* The printer never puts the value in a register (an immediate every
     * reader takes, a compare whose flags only the next branch or select
     * reads): the allocator names a register for it without reserving it. */
    bool registerless;
    /* An incoming argument or a call's result the ABI hands over extended
     * to `extended_bits` (0: unknown), by sign (extended_signed) or with
     * zeros (anvil_mir_set_vreg_extended). */
    uint16_t extended_bits;
    bool extended_signed;
    /* The value lives only in its class's narrow registers (the class
     * config's narrow_regs), whatever its width: an instruction reading or
     * writing it has only those registers' forms. */
    bool narrow;
} anvil_mir_vreg_info_t;

typedef struct {
    anvil_mir_reg_class_t reg_class;
    bool spilled;
    int phys_reg;
    int spill_slot;
} anvil_regalloc_assignment_t;

/* Register `reg` of a class config's class is register `other_reg` of
 * `other_class` too: one storage, so a value in either keeps the other
 * from holding anything where it lives, and a clobber, printer scratch or
 * write of either destroys a value in both.  Neither may be a spill
 * scratch register (anvil_regalloc_allocate refuses one); reloads take
 * neither from the pool, and a reload into an instruction's own result
 * register checks the alias. */
typedef struct {
    int reg;
    anvil_mir_reg_class_t other_class;
    int other_reg;
} anvil_regalloc_alias_t;

typedef struct {
    anvil_mir_reg_class_t reg_class;
    int num_phys_regs;
    const int *phys_regs;
    /* Registers a call preserves only in their low `preserved_bits`: a wider
     * value in one of them does not survive a call. */
    uint64_t partially_preserved;
    uint16_t preserved_bits;
    /* Arithmetic overwrites its first operand (two-address forms): a result
     * prefers the register of a first operand that dies there, which saves
     * the copy into the destination. */
    bool two_address;
    /* A select copies one arm into its result and moves the other in
     * conditionally (no conditional select into a third register; implied
     * by two_address): its result prefers an arm's register. */
    bool select_copies;
    /* Values of at most `narrow_bits` bits live only in `narrow_regs`, the
     * registers with a form of that width; 0: no restriction. */
    uint16_t narrow_bits;
    uint64_t narrow_regs;
    /* Registers a load's or store's base is best held in (a subset the
     * target keeps for bases): a value an access takes as its base prefers a
     * free one of them, any other value a free register outside them; 0:
     * no preference. */
    uint64_t base_regs;
    /* Spill scratch: the printer writes these registers only where an
     * instruction declares it (its result, clobbers or printer scratch), so
     * a reloaded value stays usable for later instructions of its block. */
    bool printer_declares_writes;
    /* Registers of this class that share storage with another class's
     * (each register at most one alias). */
    const anvil_regalloc_alias_t *aliases;
    size_t num_aliases;
} anvil_regalloc_class_config_t;
/* The register at `index` of `config`'s pool (`phys_regs` NULL: the
 * register numbered `index`). */
int anvil_regalloc_config_register(const anvil_regalloc_class_config_t *config, int index);
/* Whether `reg` is in `config`'s pool (NULL: no pool, false). */
bool anvil_regalloc_config_has_register(const anvil_regalloc_class_config_t *config, int reg);
/* The registers of `config`'s pool numbered below 64, as a mask. */
uint64_t anvil_regalloc_config_mask(const anvil_regalloc_class_config_t *config);

typedef struct {
    anvil_mir_reg_class_t reg_class;
    uint16_t size_bits;
} anvil_mir_spill_slot_info_t;

typedef struct {
    size_t size_bytes;
    uint32_t align_bytes;
    /* The IR value whose memory the slot is (anvil_mir_set_frame_slot_source):
     * debug information locates the source variables declared on it there.
     * NULL: none. */
    const anvil_value_t *source;
    /* An object in the incoming argument area, `incoming_offset` bytes
     * into it (the offsets INCOMING_STACK_ARG reads): it takes no frame
     * bytes, and anvil_mir_layout_slots places it at the printer's
     * incoming base (anvil_mir_add_incoming_slot). */
    bool incoming;
    int64_t incoming_offset;
} anvil_mir_frame_slot_info_t;

typedef struct {
    const char *label;
    const char *value;
} anvil_mir_string_literal_info_t;

typedef struct {
    const char *name;
    /* Index of the first instruction owned by this block and total ownership
       count. Instructions are not required to be contiguous; consumers must
       filter anvil_mir_instr_info_t::block rather than treating this as a
       [first_instr, first_instr + num_instrs) interval. */
    size_t first_instr;
    size_t num_instrs;
    /* A block that rarely runs (anvil_mir_set_block_cold). */
    bool cold;
} anvil_mir_block_info_t;

typedef struct {
    anvil_mir_opcode_t op;
    anvil_mir_vreg_t def;
    size_t num_uses;
    anvil_mir_block_t block;
    anvil_mir_block_t true_block;
    anvil_mir_block_t false_block;
    bool has_imm;
    int64_t imm;
    /* Effective, target-canonical calling convention for CALL.  The
       immediate remains available for ABI-specific payloads such as the
       SysV variadic vector-register count. */
    anvil_cc_t call_cc;
    anvil_memory_access_t memory_access;
    anvil_op_t ir_op;              /* ATOMIC, VECTOR and SCALAR: the IR operation */
    anvil_atomic_info_t atomic;
    unsigned named_gpr;
    unsigned named_fpr;
    size_t named_stack_bytes;
    unsigned call_effects;
    /* Implicit physical-register writes before this instruction's results.
     * Unlisted emitter scratch registers must remain excluded from allocation. */
    uint64_t clobbers[ANVIL_MIR_REG_CLASS_COUNT];
    /* Registers the printer uses as temporaries while its operands are
     * still being read: they hold none of its operands, its result or any
     * value live across it. */
    uint64_t scratch[ANVIL_MIR_REG_CLASS_COUNT];
    const char *symbol;
    int spill_slot;
    int frame_slot;
    /* LOAD/STORE with an index register: the address is base + index *
     * index_scale + imm, the index being the use after the base. 0: none. */
    uint8_t index_scale;
    /* How a narrower index widens to the address width first
     * (anvil_mir_index_extend_t). */
    uint8_t index_extend;
    /* SYMBOL_ADDR: the address comes from the global offset table; CALL to
     * a symbol: through the PLT (see anvil_symbol_uses_got). */
    bool symbol_got;
    /* SYMBOL_ADDR: what the symbol's address (without the immediate) is a
     * multiple of, a power of two; 0 when unknown. */
    uint32_t symbol_align;
    /* CALL: a sibling call (anvil_mir_set_instr_tail); CALL_STACK_ARG: an
     * argument of one, at its offset in the function's own incoming
     * stack-argument area. */
    bool tail;
    /* VECTOR FCMP: the predicate (the immediate is the lane width). */
    anvil_fcmp_pred_t fcmp_pred;
    /* VECTOR widening (ACCUM_*): the last use has this many times the lanes
     * of the result (2, 4, 8; 0 otherwise). */
    uint8_t widening;
    /* VECTOR lane conversion: ANVIL_VECTOR_SHAPE_WIDEN_LOW, WIDEN_HIGH or
     * NARROW (anvil_mir_set_instr_vector_shape); LANES otherwise. */
    uint8_t vector_shape;
    /* The register of the result's class the printer forms the result in
     * (anvil_mir_set_instr_result_reg); -1: none. */
    int result_reg;
    /* LOAD/STORE: the value's bytes in reverse order of memory's (a BSWAP
     * folded into the access, priced in the target's table as BSWAP in the
     * LOAD or STORE shape).  Never folded into another instruction's
     * memory operand. */
    bool byte_reversed;
    /* STORE: ANVIL_MIR_OP_INVALID when the value replaces memory's; ADD,
     * SUB, AND, OR or XOR when memory becomes memory OP the value, read
     * and written in one instruction (anvil_mir_fold_memory_updates). */
    anvil_mir_opcode_t memory_update;
    /* SCALAR CTLZ/CTTZ: the count of a zero operand is never read (the
     * operand is nonzero, or a select discards that count), so the
     * instruction needs no zero case. */
    bool no_zero_case;
} anvil_mir_instr_info_t;

/* An index register narrower than the address, widened as part of it. */
typedef enum {
    ANVIL_MIR_INDEX_PLAIN = 0,  /* as wide as the address */
    ANVIL_MIR_INDEX_SEXT32,     /* 32 bits, sign-extended */
    ANVIL_MIR_INDEX_ZEXT32      /* 32 bits, zero-extended */
} anvil_mir_index_extend_t;

/* Target addressing: may a `access_bits` load/store use base + index *
 * scale + disp, the index widened by `extend`? A scale of 0 asks for base
 * + disp, no index (`extend` plain): whether the access's own form encodes
 * that displacement. Targets without indexed modes pass no hook. */
typedef bool (*anvil_mir_address_mode_fn)(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend);

/* Folds base + index * scale (an ADD of a MUL/SHL by a constant, or of a
 * plain index, possibly a 32-bit index extended) into the loads and stores
 * that are its only users, and deletes the address arithmetic left without
 * uses. */
bool anvil_mir_fold_address_arithmetic(anvil_mir_func_t *func, anvil_mir_address_mode_fn legal, void *user);

/* A read-modify-write a target may perform in one instruction: memory of
 * `bits` (a general-register width) at a base, an index when `indexed`,
 * and `displacement`, becomes memory `op` (ADD, SUB, AND, OR, XOR) the
 * operand, a constant `value` when `constant`, else a register. */
typedef struct {
    anvil_mir_opcode_t op;
    uint16_t bits;
    bool constant;
    int64_t value;
    bool indexed;
    int64_t displacement;
} anvil_mir_memory_update_t;

/* Target hook: whether the target has the form `update` describes. */
typedef bool (*anvil_mir_memory_update_fn)(void *user, const anvil_mir_memory_update_t *update);

/* A STORE of `load OP x` (OP ADD, SUB, AND, OR or XOR; the load on the
 * left of a SUB) through the address the load read, in one block, the
 * load and the operation read by nothing else, neither access volatile
 * or byte-reversed, nothing between writing memory or redefining the
 * address or x: when `has_form` accepts it, the store updates memory by
 * x (memory_update OP) and the load and the operation go.  A narrow store
 * of the truncated `extend(load) OP x` is the narrow update by x's low
 * bits (the truncation then narrows x). */
bool anvil_mir_fold_memory_updates(anvil_mir_func_t *func, anvil_mir_memory_update_fn has_form, void *user);

/* Within each block, a pure integer computation repeated with the same
 * operands becomes a copy of the first (before register allocation). */
bool anvil_mir_local_cse(anvil_mir_func_t *func);

/* Replaces an unconditional branch to a block of at most `max_instrs`
 * pure instructions ending in a conditional branch with a copy of that
 * block (rotating top-tested loops). */
bool anvil_mir_duplicate_branch_targets(anvil_mir_func_t *func, size_t max_instrs);
/* Whether materializing `value` in a register of `reg_class` and
 * `size_bits` costs the target more than one instruction. */
typedef bool (*anvil_mir_expensive_constant_fn)(void *user, anvil_mir_reg_class_t reg_class, uint16_t size_bits, int64_t value);
/* What recomputing a value costs the target, for allocation: the rule
 * above for constants (NULL: every one is one instruction) and whether a
 * symbol's address takes more than one instruction.  A value recomputable
 * in one instruction gives up its register first; an expensive one
 * competes by its weight like any value. */
void anvil_mir_func_set_recompute_costs(anvil_mir_func_t *func, anvil_mir_expensive_constant_fn expensive, void *user, bool symbol_addresses_expensive);

/* A frame slot's address live across a call (an instruction that changes
 * general registers it does not define) is recomputed just before each of
 * its readers, which then need no register the calls preserve;
 * anvil_mir_merge_block_constants shares it again between calls,
 * anvil_mir_hoist_materialized_constants out of loops without them.  After
 * the printer's annotations (anvil_mir_set_instr_clobbers), so that both see
 * the same calls, and before the registerless marking: a target that takes
 * such an address in place still does. */
bool anvil_mir_materialize_frame_addresses(anvil_mir_func_t *func);
/* Moves the MOV of each expensive constant (with no other definition) out
 * of the loops containing it, into the loops' outside predecessors. */
bool anvil_mir_hoist_loop_constants(anvil_mir_func_t *func, anvil_mir_expensive_constant_fn expensive, void *user);
/* After the registerless marking (constants the printer takes as
 * immediates): the MOV of every other constant moves out of its innermost
 * loop the same way, constants hoisted to one loop alike merged.  A
 * register kept through the loop is the cost; under pressure the
 * allocator spills it and rematerializes it where it is read. */
bool anvil_mir_hoist_materialized_constants(anvil_mir_func_t *func);
/* After the hoisting: a constant, a symbol's or a frame slot's address
 * materialized again later in its block, with no call or clobber between and not read by a
 * copy, is read from the first register that holds it (the later
 * definition goes).  The allocator rematerializes it where pressure spills
 * it. */
bool anvil_mir_merge_block_constants(anvil_mir_func_t *func);
/* Moves each compare whose only reader is a later BR_COND or SELECT of its
 * block down to just before it (the allocator does so first; a backend
 * marking registerless compares runs it before). */
bool anvil_mir_sink_compares(anvil_mir_func_t *func);
/* Whether the target prints instruction `index` (`info`) without changing
 * its condition flags (condition register field, condition code). */
typedef bool (*anvil_mir_keeps_flags_fn)(void *user, const anvil_mir_func_t *func, size_t index, const anvil_mir_instr_info_t *info);
/* Whether the target prints instruction `index` (`info`), when an == 0 or
 * != 0 compare right after it tests its result, so that the compare reads
 * the flags it sets (or the two print as one test) and prints nothing of
 * its own.  Asked before allocation, from the operation alone. */
typedef bool (*anvil_mir_tests_result_fn)(const void *user, const anvil_mir_func_t *func, size_t index, const anvil_mir_instr_info_t *info);
/* Before allocation, moves the pure integer operation computing what an
 * == 0 or != 0 compare tests down to that compare, past instructions that
 * neither read its result nor write its operands, where `tests_result`
 * says the compare then needs no instruction (NULL: none moves).  A carry
 * chain's subtract stays after its borrow compare. */
bool anvil_mir_sink_tested_operations(anvil_mir_func_t *func, anvil_mir_tests_result_fn tests_result, const void *user);
/* The last reader of the result of instruction `index`, read `uses` times
 * in all, when every read is the condition of a BR_COND or SELECT of its
 * block, or with several reads also the operand of a ZEXT before the last
 * (the boolean materialized from the flags), and no instruction before the
 * last defines it again; SIZE_MAX otherwise. */
size_t anvil_mir_flag_readers_last(const anvil_mir_func_t *func, size_t index, size_t uses);
/* Where a compare's result has several readers of its block that read its
 * flags (anvil_mir_flag_readers_last), each instruction between the
 * compare and its last reader that changes the flags (`keeps` false)
 * moves: to just before the compare, with the values in that span it reads
 * (a compare with its readers there), else to just after the last reader
 * (not a branch), with the instructions in that span that read it.  Only
 * pure operations, compares and selects without clobbers or a fixed result
 * register move (one reading a fixed register only before the compare),
 * and only when every such instruction can: the readers can then all read
 * the compare's flags. */
bool anvil_mir_gather_flag_readers(anvil_mir_func_t *func, anvil_mir_keeps_flags_fn keeps, void *user);
/* An entry block of incoming-register copies ending in a compare and a
 * branch to a block that only returns splits into the test, an early
 * return and a frame block (the copies); anvil_mir_frame_block names that
 * block (0: none), where a printer may place its prologue, returning from
 * the blocks before it without an epilogue. */
bool anvil_mir_split_early_return(anvil_mir_func_t *func);
anvil_mir_block_t anvil_mir_frame_block(const anvil_mir_func_t *func);

/* Instruction scheduling (src/machine/schedule.c).  The model the
 * function is scheduled by (NULL, the default: it is not); lowering sets
 * it from the context (anvil_ctx_set_scheduling). */
void anvil_mir_func_set_sched_model(anvil_mir_func_t *func, const anvil_sched_model_t *model);
const anvil_sched_model_t *anvil_mir_func_sched_model(const anvil_mir_func_t *func);
/* The class an instruction runs as (its latency and unit in a model):
 * from its opcode, its result's register class and, for VECTOR and
 * SCALAR, its IR operation. */
anvil_sched_class_t anvil_mir_sched_class(const anvil_mir_func_t *func, size_t index);
/* Where a load or store reads or writes: an opaque location of `bytes`
 * bytes the access lies within (the lowering gives the IR address it came
 * from), and the function's rule telling two locations apart: true only
 * when they never overlap.  Accesses without a location, or of a function
 * without the rule, may touch anything. */
typedef bool (*anvil_mir_disjoint_fn)(const void *location, size_t bytes, const void *other, size_t other_bytes);
void anvil_mir_func_set_memory_disjoint(anvil_mir_func_t *func, anvil_mir_disjoint_fn disjoint);
bool anvil_mir_set_instr_memory_location(anvil_mir_func_t *func, size_t index, const void *location, size_t bytes);
/* An instruction's location (NULL: none) and its bytes in *bytes. */
const void *anvil_mir_get_instr_memory_location(const anvil_mir_func_t *func, size_t index, size_t *bytes);
/* What the scheduler takes from a target: the registers of each class
 * allocation gives and the function writes without saving them (a new
 * order raises a class's pressure up to their count, or the source
 * order's peak where that is higher), whether an instruction keeps the
 * condition flags (asked with a NULL user, as before allocation; NULL:
 * every instruction but a branch changes them), and
 * per instruction (`num_instrs` of them) whether it must stay right before
 * the next one: a fold of the printer that needs the two adjacent. */
typedef struct {
    int registers[ANVIL_MIR_REG_CLASS_COUNT];
    /* The registers allocation has in each class (0: unknown): a region
     * whose source order needs more keeps that order. */
    int allocatable[ANVIL_MIR_REG_CLASS_COUNT];
    anvil_mir_keeps_flags_fn keeps_flags;
    const bool *glued;
    size_t num_instrs;
    /* After allocation (anvil_mir_schedule_allocated): the registers of
     * each class the printer writes only where an instruction declares it
     * (its result, clobbers or printer scratch), the allocatable pool and
     * the spill scratch; an instruction reading or writing a value in any
     * other register keeps its place. */
    uint64_t declared[ANVIL_MIR_REG_CLASS_COUNT];
} anvil_mir_schedule_target_t;
/* Before allocation, by the function's model (nothing without one): each
 * block's instructions between barriers (calls, returns, branches,
 * incoming stack arguments, atomics, anything that clobbers registers or
 * reads or writes a fixed
 * register, and what is glued to them) are reordered by a list scheduler
 * that keeps every register, memory and flag dependence, takes the source
 * order unless another instruction issues sooner, and only adds registers
 * where pressure stays below the class's count.  A region's new order is
 * kept only when the model says it runs in fewer cycles.  False without
 * memory, with the function unchanged. */
bool anvil_mir_schedule(anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target);
/* After allocation, by an in-order model (nothing for another model or
 * without one): the same list scheduling with the dependences of the
 * allocated code, on the values and on their physical registers (aliases
 * included, every write an instruction declares) and spill slots, and no
 * pressure limit; copies and spill code move too.  The glue is the
 * printers' folds over the allocated order.  `changed` (when not NULL)
 * tells whether a region took a new order.  False without memory, with
 * the function unchanged. */
bool anvil_mir_schedule_allocated(anvil_mir_func_t *func, const anvil_mir_schedule_target_t *target, bool *changed);
/* The cycles `block` takes to issue and complete in its current order
 * under the function's model, from its first instruction to its last
 * result (0 without a model). */
size_t anvil_mir_block_cycles(anvil_mir_func_t *func, anvil_mir_block_t block);

/* The optional passes every backend runs before allocation, in order: a
 * sibling call's stack arguments already in their slots dropped (the
 * function's own incoming arguments passed on in place), forwarding of
 * stores into private frame slots to the loads of their bytes in the block
 * (a slot nothing then reads loses its stores and its bytes), local value
 * numbering (which also folds conversions of constants), address folding
 * with the target's `legal` modes (NULL: none), hoisting of `expensive`
 * constants out of loops (NULL: none), loop rotation by branch-target
 * duplication of what remains, and the removal of pure operations
 * (incoming arguments' loads among them) whose results nothing reads.
 * `user` goes to both hooks. */
bool anvil_mir_optimize_before_allocation(anvil_mir_func_t *func, anvil_mir_address_mode_fn legal, anvil_mir_expensive_constant_fn expensive,
                                          void *user);
/* Renumbers blocks in the order of their first instructions (the lowering
 * order), before allocation; anvil_mir_place_blocks orders them for the
 * printers after it. */
bool anvil_mir_order_blocks(anvil_mir_func_t *func);
/* Places the blocks after allocation (which it keeps): a branch's likely
 * successor (anvil_mir_set_branch_probability) after it, a loop's blocks
 * together, the rarely run ones (cold, or at most 1 /
 * ANVIL_FREQ_COLD_RATIO as frequent as the entry) at the end; the blocks
 * before the frame block stay first.  False without memory. */
bool anvil_mir_place_blocks(anvil_mir_func_t *func);
/* Whether instruction `index` defines a value from nothing (a constant, a
 * symbol's or a frame slot's address): spill materialization recomputes
 * such values instead of reloading them. */
bool anvil_mir_instr_recomputable(const anvil_mir_func_t *func, size_t index);

anvil_mir_func_t *anvil_mir_func_create(const char *name);
void anvil_mir_func_destroy(anvil_mir_func_t *func);
/* Writes `func` as text for debugging: its blocks and instructions, each
 * value followed by where allocation put it (`%7:r3` a register, `%7:s1` a
 * spill slot) once it has run. */
void anvil_mir_dump_func(FILE *out, const anvil_mir_func_t *func);

const char *anvil_mir_func_name(const anvil_mir_func_t *func);
/* Symbol binding of the function (ANVIL_LINK_EXTERNAL by default). */
void anvil_mir_func_set_linkage(anvil_mir_func_t *func, anvil_linkage_t linkage);
/* The CPU features of the processor the function is lowered for; legality
 * and printers choose instructions by them.  Lowering sets them from the
 * context; 0 (no optional feature) by default.  They are the features of
 * the target's mode, as the context keeps them (anvil_ctx_get_cpu_features:
 * a feature another mode of the family has, and what needs it, left out),
 * so a mode feature (64-bit mode), which no context request disables in
 * its mode, is there exactly where that mode's forms may print; a caller
 * setting its own mask must include its mode's features. */
void anvil_mir_func_set_cpu_features(anvil_mir_func_t *func, anvil_cpu_features_t features);
/* The alignment the function's callers keep at a call (the ABI
 * descriptor's stack alignment): lowering sets it, and the allocator and
 * the printer read whether the frame realigns from it
 * (anvil_mir_frame_realignment); 0 (unknown: no realignment) by default. */
void anvil_mir_func_set_stack_alignment(anvil_mir_func_t *func, uint32_t alignment);
uint32_t anvil_mir_func_stack_alignment(const anvil_mir_func_t *func);
/* The CPU model the function is tuned for: printers read the model's
 * performance facts where its features say only what it can run.
 * Lowering sets it from the context; ANVIL_CPU_GENERIC by default. */
void anvil_mir_func_set_cpu_model(anvil_mir_func_t *func, anvil_cpu_model_t model);
/* Where printers align the headers of hot loops (anvil_mir_loop_header_blocks):
 * to `bytes` (a power of two; 1, the default, aligns nothing), padding at
 * most `max_skip` bytes (0: as many as it takes).  Lowering sets it from
 * the context's CPU model. */
void anvil_mir_func_set_loop_alignment(anvil_mir_func_t *func, unsigned bytes, unsigned max_skip);
unsigned anvil_mir_func_loop_alignment(const anvil_mir_func_t *func, unsigned *max_skip);
/* Whether the function's FP arithmetic keeps its place and count, for the
 * flags it raises (the IR function reads the FP environment, or computes
 * in hexadecimal FP, which traps: anvil_func_set_fp_environment_access):
 * then an unused FP add, subtract or multiply stays.  Lowering sets it;
 * false by default. */
void anvil_mir_func_set_fp_environment_kept(anvil_mir_func_t *func, bool kept);
bool anvil_mir_func_fp_environment_kept(const anvil_mir_func_t *func);
/* Where the shared allocation driver writes the function after allocation
 * (anvil_mir_dump_func); NULL by default.  Lowering sets it from the
 * context (anvil_ctx_set_mir_dump). */
void anvil_mir_func_set_dump(anvil_mir_func_t *func, FILE *out);
FILE *anvil_mir_func_dump(const anvil_mir_func_t *func);
/* Whether the printer reads an incoming stack argument from one address
 * anywhere in the body (the caller's area, never written by the callee):
 * then a spilled argument is read again from there, with no spill slot or
 * store of its own (anvil_mir_instr_recomputable).  False by default. */
void anvil_mir_func_set_incoming_args_reloadable(anvil_mir_func_t *func, bool reloadable);
/* The largest frame offset the printer adds to the frame register in one
 * instruction when it computes a frame slot's address.  A slot's address
 * that several values read takes their constants into FRAME_ADDRs of
 * their own only while the frame stays within half of it (the other half
 * left to spill slots and saved registers); 0 by default: never. */
void anvil_mir_func_set_frame_reach(anvil_mir_func_t *func, int64_t bytes);
/* Whether every frame slot keeps its stores and its bytes: no load from a
 * slot becomes a copy of the value stored there (anvil_mir_optimize_before_allocation),
 * so a debugger finds each variable in its memory at every point.  Lowering
 * sets it below ANVIL_OPT_BASIC; false by default. */
void anvil_mir_func_set_keep_frame_memory(anvil_mir_func_t *func, bool keep);
anvil_cpu_features_t anvil_mir_func_cpu_features(const anvil_mir_func_t *func);
anvil_cpu_model_t anvil_mir_func_cpu_model(const anvil_mir_func_t *func);
anvil_linkage_t anvil_mir_func_linkage(const anvil_mir_func_t *func);
/* The source location the instructions added next take (no location by
 * default).  Lowering sets each IR instruction's before lowering it and
 * clears it after the body; what allocation and the printers' preparation
 * add later (spill code, rematerialized values, copies, constants hoisted
 * out of loops) has none, so the line table gives it the row printed
 * before it (line 0 at a block's start), except a frame address recomputed
 * next to each reader, which takes the reader's.  The printers take a
 * location naming a file the source's module does not hold for none. */
void anvil_mir_func_set_debug_loc(anvil_mir_func_t *func, anvil_debug_loc_t loc);
anvil_debug_loc_t anvil_mir_instr_debug_loc(const anvil_mir_func_t *func, size_t index);
/* The IR function whose source-level debug information the printers emit
 * with this one's code (NULL by default: none), when its module has debug
 * files.  The rows name the module's file table, which module code
 * generation prints and sets this after lowering; the MachineIR API prints
 * no table, so a caller leaves it NULL unless it writes the format's
 * `.file` table in the same text itself (doc/BACKENDS.md, "Debug
 * Information"). */
void anvil_mir_func_set_debug_source(anvil_mir_func_t *func, const anvil_func_t *source);
const anvil_func_t *anvil_mir_func_debug_source(const anvil_mir_func_t *func);

anvil_mir_block_t anvil_mir_add_block(anvil_mir_func_t *func,
                                      const char *name);
bool anvil_mir_set_current_block(anvil_mir_func_t *func,
                                 anvil_mir_block_t block);
anvil_mir_block_t anvil_mir_current_block(const anvil_mir_func_t *func);
size_t anvil_mir_num_blocks(const anvil_mir_func_t *func);
/* Marks a block that rarely runs (an IR cold block).  The allocator keeps
 * values out of the way of its calls (anvil_mir_split_around_cold_calls). */
bool anvil_mir_set_block_cold(anvil_mir_func_t *func, anvil_mir_block_t block, bool cold);
/* Whether the function needs a frame record (return address and frame
 * pointer saved, stack pointer moved) even with no frame bytes of its own:
 * it calls (a sibling call aside), allocates dynamically, writes stack
 * arguments (a sibling call's) or starts a variadic cursor.  A function
 * needing none and owning no frame bytes may omit its prologue and
 * epilogue; it never moves the stack pointer, so the printer reads its
 * stack-passed arguments (INCOMING_STACK_ARG, incoming frame slots) from
 * there. */
bool anvil_mir_needs_frame_record(const anvil_mir_func_t *func);
/* Whether the function has a call that returns to it (a CALL that is not a
 * sibling call): it then needs the return address saved and the outgoing
 * area its callees may use. */
bool anvil_mir_has_returning_call(const anvil_mir_func_t *func);
/* Whether `op` moves the stack pointer within the body (DYN_ALLOCA,
 * STACK_RESTORE): what the stack pointer addressed before it may lie
 * elsewhere after it, and the frame is reached through a frame pointer. */
bool anvil_mir_op_moves_stack_pointer(anvil_mir_opcode_t op);
/* Whether an instruction of the function moves the stack pointer. */
bool anvil_mir_moves_stack_pointer(const anvil_mir_func_t *func);
/* Whether an instruction of the function has opcode `op`. */
bool anvil_mir_has_op(const anvil_mir_func_t *func, anvil_mir_opcode_t op);
/* Marks in `headers` (one per block) the first printed block, in block
 * order, of each natural loop a branch from a block that is not cold
 * repeats, which printers align: the loop's first instructions then start
 * a fetch block, its header or, where placement put the latch above the
 * header, the latch (anvil_mir_block_forwards says what is printed).  Not
 * one the block printed before falls into more than a fifth as often as
 * it runs (by the block frequencies): its padding would run on each
 * fall-in. */
bool anvil_mir_loop_header_blocks(const anvil_mir_func_t *func, bool *headers);
/* How many registers of `reg_class` each instruction needs at once: the
 * values live across it, its operands and its result (registerless values
 * aside).  Before allocation: a malloc'ed array of one entry per
 * instruction, NULL without memory. */
size_t *anvil_mir_class_pressure(const anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class);
/* The natural loops of a function's block graph: a header and every block
 * that reaches a branch back to it from a block it dominates without
 * passing it, wherever they are laid out (a cold path placed after the
 * loop and jumping back into it included).  NULL without memory or for a
 * branch to no block. */
typedef struct anvil_mir_natural_loops anvil_mir_natural_loops_t;
anvil_mir_natural_loops_t *anvil_mir_natural_loops_create(const anvil_mir_func_t *func);
void anvil_mir_natural_loops_destroy(anvil_mir_natural_loops_t *loops);
/* The loop `header` heads, the innermost loop containing `block` (SIZE_MAX:
 * none), loop `loop`'s header (ANVIL_MIR_NO_BLOCK for no loop), and
 * whether loop `loop` contains `block`. */
size_t anvil_mir_natural_loop_of_header(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t header);
size_t anvil_mir_natural_loop_innermost(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t block);
anvil_mir_block_t anvil_mir_natural_loop_header(const anvil_mir_natural_loops_t *loops, size_t loop);
bool anvil_mir_natural_loop_contains(const anvil_mir_natural_loops_t *loops, size_t loop, anvil_mir_block_t block);
/* The block graph the loops come from: a block's successors and
 * predecessors (one per branch target), `count` of them. */
const size_t *anvil_mir_natural_loops_successors(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t block, size_t *count);
const size_t *anvil_mir_natural_loops_predecessors(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t block, size_t *count);
bool anvil_mir_get_block_info(const anvil_mir_func_t *func,
                              anvil_mir_block_t block,
                              anvil_mir_block_info_t *out_info);

anvil_mir_vreg_t anvil_mir_add_vreg(anvil_mir_func_t *func);
anvil_mir_vreg_t anvil_mir_add_vreg_ex(anvil_mir_func_t *func,
                                       anvil_mir_reg_class_t reg_class,
                                       uint16_t size_bits);
anvil_mir_vreg_t anvil_mir_add_vreg_typed(anvil_mir_func_t *func,
                                          anvil_mir_reg_class_t reg_class,
                                          uint16_t size_bits,
                                          bool is_signed);
const anvil_mir_vreg_info_t *
anvil_mir_get_vreg_info(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg);
bool anvil_mir_set_vreg_signed(anvil_mir_func_t *func,
                               anvil_mir_vreg_t vreg,
                               bool is_signed);
bool anvil_mir_set_live_in(anvil_mir_func_t *func, anvil_mir_vreg_t vreg,
                           bool is_live_in);
bool anvil_mir_set_registerless(anvil_mir_func_t *func, anvil_mir_vreg_t vreg, bool registerless);
/* The register of `vreg`, an incoming argument (live in) or the result of
 * the call defining it, arrives holding the value extended to `bits` (sign
 * extended when `sign`, else with zeros), as the ABI guarantees: an
 * extension of it, or of a copy of it, to at most `bits` is then a copy
 * (the target's copies move at least those bits). */
bool anvil_mir_set_vreg_extended(anvil_mir_func_t *func, anvil_mir_vreg_t vreg, uint16_t bits, bool sign);
bool anvil_mir_set_narrow(anvil_mir_func_t *func, anvil_mir_vreg_t vreg, bool narrow);
bool anvil_mir_set_fixed_reg(anvil_mir_func_t *func, anvil_mir_vreg_t vreg,
                             int phys_reg);
bool anvil_mir_clear_fixed_reg(anvil_mir_func_t *func, anvil_mir_vreg_t vreg);
bool anvil_mir_add_instr(anvil_mir_func_t *func, anvil_mir_opcode_t op,
                         anvil_mir_vreg_t def,
                         const anvil_mir_vreg_t *uses,
                         size_t num_uses);
bool anvil_mir_add_atomic(anvil_mir_func_t *func, anvil_op_t operation, anvil_mir_vreg_t def,
                          const anvil_mir_vreg_t *uses, size_t count, const anvil_atomic_info_t *info);
/* ANVIL_MIR_OP_VECTOR performing `operation` on lanes of `lane_bits`. */
bool anvil_mir_add_vector(anvil_mir_func_t *func, anvil_op_t operation, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses,
                          size_t count, unsigned lane_bits);
/* ANVIL_MIR_OP_SCALAR performing `operation` on `bits`-wide values. */
bool anvil_mir_add_scalar(anvil_mir_func_t *func, anvil_op_t operation, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses,
                          size_t count, unsigned bits);
/* ANVIL_MIR_OP_DECIMAL (its imm packed by decimal_mir.h) working in frame
 * slot `frame_slot`. */
bool anvil_mir_add_decimal(anvil_mir_func_t *func, anvil_mir_vreg_t def, const anvil_mir_vreg_t *uses, size_t count, int64_t imm, int frame_slot);
bool anvil_mir_add_instr_imm(anvil_mir_func_t *func, anvil_mir_opcode_t op,
                             anvil_mir_vreg_t def, int64_t imm);
bool anvil_mir_add_instr_imm_uses(anvil_mir_func_t *func,
                                  anvil_mir_opcode_t op,
                                  anvil_mir_vreg_t def,
                                  const anvil_mir_vreg_t *uses,
                                  size_t num_uses,
                                  int64_t imm);
bool anvil_mir_add_instr_symbol(anvil_mir_func_t *func,
                                anvil_mir_opcode_t op,
                                anvil_mir_vreg_t def,
                                const anvil_mir_vreg_t *uses,
                                size_t num_uses,
                                const char *symbol);
bool anvil_mir_add_instr_symbol_imm(anvil_mir_func_t *func,
                                    anvil_mir_opcode_t op,
                                    anvil_mir_vreg_t def,
                                    const anvil_mir_vreg_t *uses,
                                    size_t num_uses,
                                    const char *symbol,
                                    int64_t imm);
bool anvil_mir_add_call(anvil_mir_func_t *func,
                        anvil_mir_vreg_t def,
                        const anvil_mir_vreg_t *uses,
                        size_t num_uses,
                        const char *symbol,
                        anvil_cc_t call_cc,
                        bool has_abi_imm,
                        int64_t abi_imm);
/* A frame object of `size_bytes` (any size) aligned to `align_bytes` (a
 * power of two). */
int anvil_mir_add_frame_slot(anvil_mir_func_t *func,
                             size_t size_bytes,
                             uint32_t align_bytes);
/* Frame slot `frame_slot` is the memory of IR value `source` (an alloca). */
bool anvil_mir_set_frame_slot_source(anvil_mir_func_t *func, int frame_slot, const anvil_value_t *source);
/* A frame slot that is the `size_bytes` the caller left `offset` bytes into
 * the incoming argument area, aligned to `align_bytes` there: a by-value
 * argument the callee reads in place.  It takes no frame bytes, and it is
 * never private to the frame (the caller wrote it). */
int anvil_mir_add_incoming_slot(anvil_mir_func_t *func, size_t size_bytes, uint32_t align_bytes, int64_t offset);
/* Whether a frame slot other than an incoming one takes frame bytes (a
 * slot whose stores went keeps none). */
bool anvil_mir_has_local_frame_slots(const anvil_mir_func_t *func);
/* The largest alignment a frame slot may take on a target whose prologue
 * realigns its frame (anvil_mir_frame_realignment): a page. */
enum { ANVIL_MIR_FRAME_ALIGN_MAX = 4096 };
/* The alignment the prologue gives the frame beyond what the callers keep
 * at a call (anvil_mir_func_stack_alignment): the largest alignment of a
 * frame slot other than an incoming one (a slot of alignment 0 takes
 * `default_align`) where that exceeds it, else 0 (no realignment).  The
 * frame slots and the stack alignment are set at lowering, so the
 * allocator and the printer read the same answer. */
uint32_t anvil_mir_frame_realignment(const anvil_mir_func_t *func, uint32_t default_align);
/* Whether frame slot `slot` (a spill where negative) is the function's
 * own, not an incoming one (the caller's): a realigned frame addresses its
 * own slots from the realigned base. */
bool anvil_mir_slot_is_own(const anvil_mir_func_t *func, int slot);
/* Lays the frame slots out from byte offset `start` upward (incoming slots
 * aside: their offsets are left 0), each slot's
 * address aligned to its alignment (`default_align` when 0): the address is
 * the frame base plus the offset, or minus it when `record_end` (frames
 * addressed downward from a frame pointer: offsets[i] then receives the
 * slot's end, otherwise its start), the base lying `base_misalign` bytes
 * above a multiple of `max_align`.  Fails, rather than misplacing data,
 * when a slot needs more than `max_align` (what the target's stack
 * alignment guarantees) or the frame exceeds INT_MAX. */
bool anvil_mir_layout_frame_slots(const anvil_mir_func_t *func,
                                  int start,
                                  uint32_t default_align,
                                  uint32_t max_align,
                                  uint32_t base_misalign,
                                  bool record_end,
                                  int *offsets,
                                  int *end);
/* Lays the spill slots out from byte offset `start` upward like the frame
 * slots: each takes a multiple of `unit` bytes aligned to `unit`, or, when
 * `unit` is 0, its own size aligned to that size (at most `max_align`). */
bool anvil_mir_layout_spill_slots(const anvil_mir_func_t *func, int start, uint32_t unit, uint32_t max_align, bool record_end, int *offsets, int *end);
/* A printer's rules for both layouts above. */
typedef struct {
    uint32_t frame_default_align;
    uint32_t frame_max_align;
    uint32_t spill_unit;
    uint32_t spill_max_align;
    bool record_end;
    /* How far the frame base lies above a multiple of frame_max_align (the
     * stack alignment). */
    uint32_t frame_base_misalign;
    /* How far the incoming argument area lies above the frame base: an
     * incoming slot k bytes into it is at base + incoming_base + k, so it
     * receives the offset -(incoming_base + k) when record_end, else
     * incoming_base + k. */
    int32_t incoming_base;
} anvil_mir_slot_rules_t;
/* Allocates the frame and the spill slots' offsets (at least one entry
 * each, zeroed), lays the frame slots out from `start` and the spill slots
 * after them; `end` receives the offset past both.  On failure nothing
 * stays allocated. */
bool anvil_mir_layout_slots(const anvil_mir_func_t *func, int start, const anvil_mir_slot_rules_t *rules, int **frame_offsets, size_t *num_frame,
                            int **spill_offsets, size_t *num_spill, int *end);
/* The same for a frame that realigns to `realign` (anvil_mir_frame_realignment):
 * the slots laid out from 0 with `rules` aligned to it from an aligned base,
 * addressed from the end of an area of their own above `outgoing` bytes of
 * outgoing arguments; `area` receives its size, a multiple of `realign`. */
bool anvil_mir_layout_realigned_slots(const anvil_mir_func_t *func, const anvil_mir_slot_rules_t *rules, uint32_t realign, int outgoing, int **frame_offsets,
                                      size_t *num_frame, int **spill_offsets, size_t *num_spill, int *area);
/* The bytes the outgoing stack arguments of the function's calls reach:
 * each CALL_STACK_ARG at its offset, the value rounded up to whole slots of
 * `slot_bytes` (a sibling call's in the incoming area aside).  False for a
 * malformed argument. */
bool anvil_mir_outgoing_stack_bytes(const anvil_mir_func_t *func, uint32_t slot_bytes, int *bytes);
/* The bytes the stack arguments from instruction `first` on reach, as
 * above, sibling calls' included. */
bool anvil_mir_stack_args_reach(const anvil_mir_func_t *func, size_t first, uint32_t slot_bytes, int *bytes);
/* The bytes into the incoming argument area the function addresses: each
 * INCOMING_STACK_ARG and sibling call's CALL_STACK_ARG at its offset (the
 * value rounded up to whole slots of `slot_bytes`), each VA_START's named
 * stack bytes (where its overflow area starts) and each incoming frame
 * slot's end.  False for a malformed one or a reach past INT_MAX: a printer
 * adds it to the frame's size to address the area. */
bool anvil_mir_incoming_area_reach(const anvil_mir_func_t *func, uint32_t slot_bytes, int *bytes);
/* The outgoing argument area a frame reserves: the stack arguments' bytes
 * (above), plus `home_bytes` (the callee's register home area, Win64) when
 * the function calls anything but sibling calls, rounded up to `align`.
 * False for a malformed argument or stack arguments with no call. */
bool anvil_mir_outgoing_area(const anvil_mir_func_t *func, uint32_t slot_bytes, int home_bytes, uint32_t align, int *bytes);
bool anvil_mir_add_frame_addr(anvil_mir_func_t *func,
                              anvil_mir_vreg_t def,
                              int frame_slot);
int anvil_mir_add_string_literal(anvil_mir_func_t *func,
                                 const char *value,
                                 const char **out_label);
bool anvil_mir_add_branch(anvil_mir_func_t *func,
                          anvil_mir_block_t target);
bool anvil_mir_add_cond_branch(anvil_mir_func_t *func,
                               anvil_mir_vreg_t cond,
                               anvil_mir_block_t true_block,
                               anvil_mir_block_t false_block);
/* The probability that the BR_COND at `index` goes to its true block, a
 * numerator over ANVIL_PROB_ONE (anvil_analysis.h), clamped to 1 to
 * ANVIL_PROB_ONE - 1; 0 is not known: a BR_COND without one goes either way
 * as often.  Copies of the branch keep it. */
bool anvil_mir_set_branch_probability(anvil_mir_func_t *func, size_t index, uint32_t probability);
/* The probability of the BR_COND at `index` going to its true target,
 * ANVIL_PROB_ONE / 2 when none is known; 0 for any other instruction. */
uint32_t anvil_mir_branch_probability(const anvil_mir_func_t *func, size_t index);
/* The same for the instruction just added, the BR_COND a lowering emitted. */
bool anvil_mir_note_branch_probability(anvil_mir_func_t *func, uint32_t probability);

size_t anvil_mir_num_vregs(const anvil_mir_func_t *func);
/* The widest vreg of `reg_class` in `func`, in bits (0 without one). */
uint16_t anvil_mir_widest_vreg_bits(const anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class);
size_t anvil_mir_num_instrs(const anvil_mir_func_t *func);
bool anvil_mir_get_instr_info(const anvil_mir_func_t *func, size_t index,
                              anvil_mir_instr_info_t *out_info);

/* Attach source memory semantics to memory operations emitted since first.
 * Split accesses conservatively cap the guaranteed alignment to their width. */
bool anvil_mir_annotate_memory(anvil_mir_func_t *func, size_t first, const anvil_memory_access_t *access);
/* Calls start with ANVIL_EFFECT_ALL. A lowering may propagate an IR contract
 * to calls appended since first; helper calls from other IR operations retain
 * the conservative default. Non-call instructions carry zero call_effects. */
bool anvil_mir_annotate_call_effects(anvil_mir_func_t *func, size_t first, unsigned effects);
bool anvil_mir_set_instr_clobbers(anvil_mir_func_t *func, size_t index, anvil_mir_reg_class_t reg_class, uint64_t mask);
bool anvil_mir_set_instr_scratch(anvil_mir_func_t *func, size_t index, anvil_mir_reg_class_t reg_class, uint64_t mask);
/* The printer forms the result of instruction `index` in register `reg` of
 * the result's class (the one register a division or a high product
 * leaves it in) and copies it from there into the result's register
 * unless the two are one.  The register may be among the instruction's
 * printer scratch: it still holds no operand and no value live across the
 * instruction, but it may hold the result, which the allocator prefers to
 * place there.  -1 clears it.  Before allocation only. */
bool anvil_mir_set_instr_result_reg(anvil_mir_func_t *func, size_t index, int reg);
/* The printer reads operand `operand` of instruction `index` from register
 * `reg` of its class (a shift count), copying it there first unless it is
 * there already.  The register may be among the instruction's printer
 * scratch: the operand may still be placed in it, the allocator prefers
 * that, and it may stay live across the instruction there, as long as it is
 * no other operand and not the result.  -1 clears it.  Before allocation
 * only. */
bool anvil_mir_set_instr_operand_reg(anvil_mir_func_t *func, size_t index, size_t operand, int reg);
/* A ZEXT or SEXT that the printer prints as a copy of its operand (the
 * operand's register already holds the extended value), so the allocator
 * takes it for a copy when it chooses registers: one register for both
 * prints nothing.  Before allocation only. */
bool anvil_mir_set_instr_prints_copy(anvil_mir_func_t *func, size_t index, bool prints_copy);
bool anvil_mir_set_instr_symbol_got(anvil_mir_func_t *func, size_t index, bool got);
bool anvil_mir_set_instr_symbol_align(anvil_mir_func_t *func, size_t index, uint32_t align);
/* Makes a CALL without a result a sibling call: the printer releases the
 * frame (callee-saved registers restored) and jumps to the callee, which
 * returns to this function's caller; a RET without operands follows it in
 * its block and prints nothing.  On a CALL_STACK_ARG of such a call: the
 * argument goes to the function's own incoming stack-argument area, which
 * the function then never reads again (no incoming argument is reloaded
 * from it). */
bool anvil_mir_set_instr_tail(anvil_mir_func_t *func, size_t index);
bool anvil_mir_set_instr_fcmp_pred(anvil_mir_func_t *func, size_t index, anvil_fcmp_pred_t predicate);
bool anvil_mir_set_instr_widening(anvil_mir_func_t *func, size_t index, unsigned ratio);
bool anvil_mir_set_instr_byte_reversed(anvil_mir_func_t *func, size_t index, bool reversed);
bool anvil_mir_set_instr_no_zero_case(anvil_mir_func_t *func, size_t index, bool no_zero_case);
bool anvil_mir_set_instr_vector_shape(anvil_mir_func_t *func, size_t index, anvil_vector_shape_t shape);
anvil_mir_vreg_t anvil_mir_get_instr_use(const anvil_mir_func_t *func,
                                         size_t instr_index,
                                         size_t use_index);

void anvil_mir_clear_allocations(anvil_mir_func_t *func);
bool anvil_mir_add_va_start(anvil_mir_func_t *func, anvil_mir_vreg_t def, int frame_slot, unsigned named_gpr, unsigned named_fpr, size_t named_stack_bytes);
bool anvil_mir_coalesce_copies(anvil_mir_func_t *func);
bool anvil_regalloc_linear_scan(anvil_mir_func_t *func, int num_phys_regs);
bool anvil_regalloc_linear_scan_classes(
    anvil_mir_func_t *func,
    const anvil_regalloc_class_config_t *configs,
    size_t num_configs);
bool anvil_mir_materialize_spills(
    anvil_mir_func_t *func,
    const anvil_regalloc_class_config_t *scratch_configs,
    size_t num_scratch_configs);
/* Allocation and spill materialization with each class's whole pool
 * (`configs`), the spill scratch registers (`scratch_configs`, part of the
 * pool) reloading spilled values where nothing occupies them.  Where that
 * cannot be shown, allocates again with the first 1, 2, ... scratch
 * registers of each class kept out of the pool, until all of them are. */
bool anvil_regalloc_allocate(
    anvil_mir_func_t *func,
    const anvil_regalloc_class_config_t *configs,
    size_t num_configs,
    const anvil_regalloc_class_config_t *scratch_configs,
    size_t num_scratch_configs);

const anvil_regalloc_assignment_t *
anvil_mir_get_assignment(const anvil_mir_func_t *func, anvil_mir_vreg_t vreg);
/* The register of another class that shares storage with register `reg`
 * of `reg_class` in the function's allocation (anvil_regalloc_alias_t):
 * true with it in *other_class and *other_reg, false for none. */
bool anvil_mir_get_register_alias(const anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class, int reg, anvil_mir_reg_class_t *other_class,
                                  int *other_reg);
/* Whether two registers are one storage: the same register, or aliases. */
bool anvil_mir_registers_overlap(const anvil_mir_func_t *func, anvil_mir_reg_class_t class_a, int a, anvil_mir_reg_class_t class_b, int b);
/* After allocation: per block, where a branch to it arrives.  A block
 * holding only copies within one register and a jump prints nothing, and
 * a branch to it goes where the jump goes, past every such block, to a
 * printed one; every other block is its own (the entry, the frame block and
 * blocks of a cycle of jumps among them included).  Fills `forward`
 * (num_blocks entries); false on allocation failure. */
bool anvil_mir_block_forwards(const anvil_mir_func_t *func, anvil_mir_block_t *forward);
size_t anvil_mir_num_spills(const anvil_mir_func_t *func);
bool anvil_mir_get_spill_slot_info(const anvil_mir_func_t *func,
                                   int spill_slot,
                                   anvil_mir_spill_slot_info_t *out_info);
size_t anvil_mir_num_frame_slots(const anvil_mir_func_t *func);
bool anvil_mir_get_frame_slot_info(const anvil_mir_func_t *func,
                                   int frame_slot,
                                   anvil_mir_frame_slot_info_t *out_info);
size_t anvil_mir_num_string_literals(const anvil_mir_func_t *func);
bool anvil_mir_get_string_literal_info(
    const anvil_mir_func_t *func,
    size_t index,
    anvil_mir_string_literal_info_t *out_info);

bool anvil_mir_verify(const anvil_mir_func_t *func,
                      char *error,
                      size_t error_len);

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_MACHINE_H */
