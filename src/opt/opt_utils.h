/*
 * ANVIL - Shared helpers for optimisation passes.
 *
 * The helpers the passes share (replace_uses, is_const_int, ...), so that
 * they agree on semantics.
 */

#ifndef ANVIL_OPT_UTILS_H
#define ANVIL_OPT_UTILS_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Shared, target-width-aware evaluator. NULL means unsupported or unsafe to fold. */
anvil_value_t *anvil_opt_fold_integer(anvil_ctx_t *ctx, const anvil_instr_t *instr, anvil_value_t *left, anvil_value_t *right);

static inline unsigned anvil_opt_call_effects(const anvil_instr_t *instr)
{
    return anvil_instr_call_effects(instr);
}

/* ---------------------------------------------------------------------------
 * Instruction erasure.
 *
 * Instructions are context-owned and released with the context.  Optimizers
 * therefore erase an instruction by unlinking it from its block, while the
 * ownership chain keeps the allocation alive.  Keeping the old next pointer
 * also makes erase-during-iteration safe.  Every pass must leave independently
 * verifiable IR; a non-canonical NOP with operands/result is not valid IR.
 * ------------------------------------------------------------------------- */

static inline bool anvil_opt_erase_instr(anvil_instr_t *instr)
{
    if (!instr || !instr->parent) return false;

    anvil_block_t *block = instr->parent;
    if (instr->prev) instr->prev->next = instr->next;
    else block->first = instr->next;

    if (instr->next) instr->next->prev = instr->prev;
    else block->last = instr->prev;

    /* The builder cursor may still name a context-owned instruction that was
     * just erased. Repair it before clearing parent so subsequent appends are
     * well-defined. Keep `next` as an iteration cursor, but clear parent/prev
     * to make a second erase a harmless false return. */
    anvil_ctx_t *ctx = block->parent && block->parent->parent
        ? block->parent->parent->ctx : NULL;
    if (ctx && ctx->insert_point == instr) ctx->insert_point = block->last;
    instr->parent = NULL;
    instr->prev = NULL;

    return true;
}

/* The one value a PHI takes, ignoring its own result (what only flows
 * around a loop), or NULL when it takes more than one.  In a block other
 * than the entry that value dominates the PHI's block, so it may replace
 * the PHI (the entry can be a loop header whose PHI reads a later value). */
static inline anvil_value_t *anvil_opt_phi_single_value(const anvil_instr_t *phi)
{
    anvil_value_t *single = NULL;
    for (size_t incoming = 0; incoming < phi->num_operands; incoming++) {
        anvil_value_t *value = phi->operands[incoming];
        if (value == phi->result || value == single)
            continue;
        if (single)
            return NULL;
        single = value;
    }
    return single;
}

/* Types mem2reg keeps in values: integers, floating point, pointers. */
static inline bool anvil_opt_scalar_type(const anvil_type_t *type)
{
    return type && ((type->kind >= ANVIL_TYPE_I1 && type->kind <= ANVIL_TYPE_F64) || type->kind == ANVIL_TYPE_PTR);
}

/* The blocks and instructions one search over the paths from or to a memory
 * access reads at most (load elimination's joins, dead-store elimination's
 * overwrites). */
#define ANVIL_OPT_PATH_SEARCH_BLOCKS 64
#define ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS 1024

/* Effects through which memory as it stands at a call may be seen
 * whatever the call reads: control may leave through it (a trap, an
 * unwind, a nonlocal transfer, a call that never ends), or others observe
 * what it does. */
enum {
    ANVIL_OPT_CALL_ESCAPES = ANVIL_EFFECT_MAY_TRAP | ANVIL_EFFECT_MAY_UNWIND | ANVIL_EFFECT_MAY_NOT_RETURN | ANVIL_EFFECT_OBSERVABLE,
    /* A call with none of these leaves memory and what others see as they were. */
    ANVIL_OPT_CALL_CHANGES = ANVIL_EFFECT_WRITE_MEMORY | ANVIL_EFFECT_OBSERVABLE,
};

/* Whether a call may observe the memory at `pointer` as it stands when the
 * call runs: it may read it (anvil_memory_call_touches), or the state there
 * may be seen through an escaping effect. */
static inline bool anvil_opt_call_observes(const anvil_instr_t *call, const anvil_value_t *pointer)
{
    return (anvil_opt_call_effects(call) & ANVIL_OPT_CALL_ESCAPES) || anvil_memory_call_touches(call, pointer, false);
}

/* Whether a call must run where the program runs it: it writes memory or
 * has an escaping effect.  Any other call computes its result from its
 * arguments and the memory it reads, without faulting: unused it may go,
 * and it may run ahead of where it was (speculated). */
static inline bool anvil_opt_call_kept(const anvil_instr_t *call)
{
    return (anvil_opt_call_effects(call) & (ANVIL_EFFECT_WRITE_MEMORY | ANVIL_OPT_CALL_ESCAPES)) != 0;
}

/* Whether a second call with the callee and arguments of an earlier one,
 * which returned, returns the same value when no memory it may read changed
 * in between: it writes nothing and nothing observes it. */
static inline bool anvil_opt_call_repeatable(const anvil_instr_t *call)
{
    return call->result && !(anvil_opt_call_effects(call) & ANVIL_OPT_CALL_CHANGES);
}

/* A load or a store, plain or masked: the memory it may touch, `*size`
 * bytes at `*pointer` (a masked access's whole vector: the passes treat it
 * as an access of that memory that no other access replaces or forwards),
 * and in `*write` whether it writes.  False for any other instruction and a
 * malformed one. */
static inline bool anvil_opt_access_range(const anvil_instr_t *instr, anvil_value_t **pointer, size_t *size, bool *write)
{
    bool load = instr->op == ANVIL_OP_LOAD || instr->op == ANVIL_OP_MASKED_LOAD;
    if (!load && instr->op != ANVIL_OP_STORE && instr->op != ANVIL_OP_MASKED_STORE)
        return false;
    size_t operands = (load ? 1u : 2u) + anvil_op_is_masked_access(instr->op);
    if (instr->num_operands != operands || (load && !instr->result))
        return false;
    *pointer = instr->operands[load ? 0 : 1];
    *size = load ? instr->result->type->size : instr->operands[0]->type->size;
    *write = !load;
    return true;
}

/* Whether `instr` may change memory a call reads: a store (masked too), a
 * block memory operation that writes, an atomic or volatile access, a call
 * that writes memory or is observable. */
static inline bool anvil_opt_may_change_memory(const anvil_instr_t *instr)
{
    if (instr->op == ANVIL_OP_CALL)
        return (anvil_opt_call_effects(instr) & ANVIL_OPT_CALL_CHANGES) != 0;
    return instr->op == ANVIL_OP_STORE || instr->op == ANVIL_OP_MASKED_STORE || anvil_mem_op_writes(instr->op) || anvil_op_is_atomic(instr->op) ||
           instr->memory_access.is_volatile;
}

/* Whether `instr` may change memory `call` reads: as above, a store or a
 * block write (volatile or not) only where the call may read. */
static inline bool anvil_opt_changes_call_memory(const anvil_instr_t *instr, const anvil_instr_t *call)
{
    if ((instr->op == ANVIL_OP_STORE && instr->num_operands == 2) || (instr->op == ANVIL_OP_MASKED_STORE && instr->num_operands == 3))
        return anvil_memory_call_touches(call, instr->operands[1], false);
    if (anvil_mem_op_writes(instr->op) && instr->num_operands == 3)
        return anvil_memory_call_touches(call, instr->operands[ANVIL_MEM_OPERAND_DST], false);
    return anvil_opt_may_change_memory(instr);
}

/* A detached instruction of `op` on one or two operands (NULL: none). */
static inline anvil_instr_t *anvil_opt_make_instr(anvil_ctx_t *ctx, anvil_op_t op, anvil_type_t *type, anvil_value_t *first, anvil_value_t *second,
                                                  const char *name)
{
    anvil_instr_t *instr = anvil_instr_create(ctx, op, type, name);
    if (!instr || (first && !anvil_instr_add_operand(instr, first)) || (second && !anvil_instr_add_operand(instr, second)))
        return NULL;
    return instr;
}

/* Data global `global` as an operand of an instruction that takes no
 * global (anvil_sem_operand_is_address: a bitcast, an arithmetic one): its
 * address as a constant `byte_pointer`. */
static inline anvil_value_t *anvil_opt_global_bytes(anvil_value_t *global, anvil_type_t *byte_pointer)
{
    anvil_value_t *address = anvil_const_symbol_addr(global);
    return address ? anvil_const_ptr_cast(address, byte_pointer) : NULL;
}

/* The address `offset` bytes past `base` (a pointer or a data global) as a
 * pointer to `type`: a byte view of `base`, the GEP and the typed pointer,
 * each instruction appended to `made` (at `*count`); the last one, NULL on
 * failure. */
static inline anvil_instr_t *anvil_opt_offset_address(anvil_ctx_t *ctx, anvil_value_t *base, size_t offset, anvil_type_t *type, anvil_instr_t **made,
                                                      size_t *count)
{
    anvil_type_t *typed = anvil_type_ptr(ctx, type);
    anvil_type_t *byte = anvil_type_u8(ctx);
    anvil_type_t *bytes = byte ? anvil_type_ptr(ctx, byte) : NULL;
    if (!typed || !bytes || offset > INT32_MAX)
        return NULL;
    if (base->kind == ANVIL_VAL_GLOBAL && !(base = anvil_opt_global_bytes(base, bytes)))
        return NULL;
    if (offset) {
        anvil_value_t *at_offset = anvil_const_i32(ctx, (int32_t)offset);
        anvil_instr_t *view = anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, bytes, base, NULL, "offset.bytes");
        anvil_instr_t *at = view && at_offset ? anvil_opt_make_instr(ctx, ANVIL_OP_GEP, bytes, view->result, at_offset, "offset.at") : NULL;
        if (!at)
            return NULL;
        at->aux_type = byte;
        made[(*count)++] = view;
        made[(*count)++] = at;
        base = at->result;
    }
    anvil_instr_t *address = anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, typed, base, NULL, "offset.address");
    if (address)
        made[(*count)++] = address;
    return address;
}

static inline bool anvil_opt_is_int_constant(const anvil_value_t *value, int64_t constant)
{
    return value->kind == ANVIL_VAL_CONST_INT && value->data.i == constant;
}

/* Whether `instr` is (x ^ s) - s, s = x >> (w - 1) arithmetic: the
 * absolute value as const_fold.c's write_abs spells it on a scalar. */
static inline bool anvil_opt_sign_mask_magnitude(const anvil_instr_t *instr)
{
    if (instr->op != ANVIL_OP_SUB || instr->num_operands != 2 || !instr->result || instr->operands[0]->kind != ANVIL_VAL_INSTR ||
        instr->operands[1]->kind != ANVIL_VAL_INSTR || !anvil_type_is_integer(instr->result->type))
        return false;
    const anvil_instr_t *flipped = instr->operands[0]->data.instr, *sign = instr->operands[1]->data.instr;
    if (sign->op != ANVIL_OP_SAR || sign->num_operands != 2 || !anvil_opt_is_int_constant(sign->operands[1], (int64_t)anvil_type_bit_width(instr->result->type) - 1) ||
        flipped->op != ANVIL_OP_XOR || flipped->num_operands != 2)
        return false;
    const anvil_value_t *x = sign->operands[0];
    return (flipped->operands[0] == x && flipped->operands[1] == instr->operands[1]) || (flipped->operands[1] == x && flipped->operands[0] == instr->operands[1]);
}

/* The simpler form of SELECT `instr` (in a block): equal arms are that
 * arm, a known condition picks one, x != 0 ? e(x) : e(0) is e(x) (e integer
 * operations of x, such as a bit count), a select of a comparison of its
 * arms becomes their minimum or maximum in place (*changed) where the
 * target prices it (vectors; scalars of two variables), select(c, 1, 0) is
 * zext(c),
 * select(c, -1, 0) sext(c) (both inserted before it), select(c, x +/- 1,
 * x) becomes x +/- zext(c) and select(x < 0, -x, x) the absolute value
 * (ABS where the target prices it) in place (*changed).  NULL when nothing
 * folds or an allocation fails.  Constant folding and the if-conversion of
 * simplify_cfg apply it (const_fold.c). */
anvil_value_t *anvil_opt_fold_select(anvil_ctx_t *ctx, anvil_instr_t *instr, bool *changed);

/* The minimum or maximum select(compare(p, q), chosen, other) computes
 * when its arms are p and q in either order (an integer order compare, its
 * signedness the result's): ANVIL_OP_SMIN, SMAX, UMIN or UMAX; NOP
 * otherwise.  Where p equals q both arms agree. */
anvil_op_t anvil_opt_min_max_of(anvil_op_t compare, const anvil_value_t *p, const anvil_value_t *q, const anvil_value_t *chosen,
                                const anvil_value_t *other);

/* simplify_cfg without jump threading on value facts, for a pass that
 * cleans the CFG it changed before the pipeline's own run: false (context
 * error set) only on failure, *changed whether the IR changed. */
bool anvil_opt_clean_cfg(anvil_func_t *func, bool *changed);

/* Whether strength reduction makes the AND of two boolean tests (or, with
 * `either`, their OR) one compare: two tests bounding one value against
 * constants, or two range checks whose starts differ in one bit. */
bool anvil_opt_tests_combine(const anvil_value_t *first, const anvil_value_t *second, bool either);

/* The cost of the absolute value of `vector`'s lanes (a vector type only): the target's ABS
 * lane form, else the sequence the legalization writes in its place (the
 * sign mask, XOR and SUB); 0 when it has neither (const_fold.c). */
unsigned anvil_opt_abs_lanes_cost(anvil_ctx_t *ctx, anvil_type_t *vector);

/* A detached PHI with room for `capacity` incoming values (appended with
 * anvil_opt_phi_append); NULL when an allocation fails. */
static inline anvil_instr_t *anvil_opt_make_phi(anvil_ctx_t *ctx, anvil_type_t *type, size_t capacity, const char *name)
{
    anvil_instr_t *phi = anvil_instr_create(ctx, ANVIL_OP_PHI, type, name);
    if (!phi || !capacity || !anvil_instr_reserve_operands(phi, capacity) || !(phi->phi_blocks = anvil_ctx_calloc(ctx, capacity, sizeof(*phi->phi_blocks))))
        return NULL;
    phi->phi_capacity = capacity;
    return phi;
}

/* Room in `phi` for `count` incoming values in all, so that adding them
 * (anvil_phi_add_incoming, anvil_opt_phi_append) cannot fail on allocation;
 * false when an allocation fails. */
static inline bool anvil_opt_phi_reserve(anvil_ctx_t *ctx, anvil_instr_t *phi, size_t count)
{
    if (!anvil_instr_reserve_operands(phi, count))
        return false;
    if (phi->phi_capacity >= count)
        return true;
    anvil_block_t **blocks = anvil_ctx_realloc(ctx, phi->phi_blocks, count * sizeof(*blocks));
    if (!blocks)
        return false;
    phi->phi_blocks = blocks;
    phi->phi_capacity = count;
    return true;
}

/* Appends an incoming value to a PHI made by anvil_opt_make_phi, within
 * its capacity. */
static inline void anvil_opt_phi_append(anvil_instr_t *phi, anvil_value_t *value, anvil_block_t *block)
{
    size_t at = phi->num_phi_incoming++;
    phi->operands[at] = value;
    phi->phi_blocks[at] = block;
    phi->num_operands = phi->num_phi_incoming;
}

/* Whether `pred`'s terminator names `target`. */
static inline bool anvil_opt_branches_to(const anvil_block_t *pred, const anvil_block_t *target)
{
    const anvil_instr_t *term = pred ? pred->last : NULL;
    if (!term || !target || (term->op != ANVIL_OP_BR && term->op != ANVIL_OP_BR_COND && term->op != ANVIL_OP_SWITCH))
        return false;
    if (term->true_block == target || (term->op == ANVIL_OP_BR_COND && term->false_block == target))
        return true;
    for (size_t i = 0; term->op == ANVIL_OP_SWITCH && term->switch_blocks && i < term->num_switch_cases; i++)
        if (term->switch_blocks[i] == target)
            return true;
    return false;
}

/* Every edge of `term` to `from` leads to `to` instead: the targets
 * anvil_opt_branches_to reads (BR its one, BR_COND both, SWITCH its default
 * and cases).  Any other instruction, NULL included, and a BR's unused
 * false_block are left alone, so a walk may pass every block's last
 * instruction, a block still being built or ending in RET among them. */
static inline void anvil_opt_redirect_edge(anvil_instr_t *term, const anvil_block_t *from, anvil_block_t *to)
{
    if (!term || (term->op != ANVIL_OP_BR && term->op != ANVIL_OP_BR_COND && term->op != ANVIL_OP_SWITCH))
        return;
    if (term->true_block == from)
        term->true_block = to;
    if (term->op == ANVIL_OP_BR_COND && term->false_block == from)
        term->false_block = to;
    for (size_t i = 0; term->op == ANVIL_OP_SWITCH && term->switch_blocks && i < term->num_switch_cases; i++)
        if (term->switch_blocks[i] == from)
            term->switch_blocks[i] = to;
}

/* Whether the terminator of a block of `func` other than `except` (NULL:
 * none excepted) names `target`. */
static inline bool anvil_opt_entered_from_other(const anvil_func_t *func, const anvil_block_t *target, const anvil_block_t *except)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        if (block != except && anvil_opt_branches_to(block, target))
            return true;
    return false;
}

/* Removes the PHI's incoming entry from the first edge of `block`; false
 * when it has none. */
static inline bool anvil_opt_phi_remove_incoming(anvil_instr_t *phi, const anvil_block_t *block)
{
    for (size_t item = 0; item < phi->num_phi_incoming; item++) {
        if (phi->phi_blocks[item] != block)
            continue;
        for (size_t next = item + 1; next < phi->num_phi_incoming; next++) {
            phi->operands[next - 1] = phi->operands[next];
            phi->phi_blocks[next - 1] = phi->phi_blocks[next];
        }
        phi->num_phi_incoming--;
        phi->num_operands--;
        return true;
    }
    return false;
}

/* The terminator `branch` becomes a jump to `target`, its operands released
 * (nothing is allocated); the PHIs of the blocks it no longer reaches are
 * the caller's. */
static inline void anvil_opt_make_jump(anvil_instr_t *branch, anvil_block_t *target)
{
    branch->op = ANVIL_OP_BR;
    branch->true_block = target;
    branch->false_block = NULL;
    anvil_branch_drop_weights(branch);
    free(branch->operands);
    branch->operands = NULL;
    branch->num_operands = 0;
    branch->operands_capacity = 0;
}

/* The source of `instr` where it is a bitcast between integers of one
 * width (C's casts between signed and unsigned), NULL otherwise. */
static inline anvil_value_t *anvil_opt_integer_reinterpretation(const anvil_instr_t *instr)
{
    if (!instr || instr->op != ANVIL_OP_BITCAST || instr->num_operands != 1 || !instr->result)
        return NULL;
    anvil_value_t *source = instr->operands[0];
    if (!anvil_type_is_integer(source->type) || !anvil_type_is_integer(instr->result->type) || source->type->kind == ANVIL_TYPE_I1 ||
        instr->result->type->kind == ANVIL_TYPE_I1 || anvil_type_bit_width(source->type) != anvil_type_bit_width(instr->result->type))
        return NULL;
    return source;
}

/* Both operands are required: a missing one (a constant that could not be
 * made) fails like an allocation. */
static inline anvil_instr_t *anvil_opt_make_binary(anvil_ctx_t *ctx, anvil_op_t op, anvil_type_t *type, anvil_value_t *left, anvil_value_t *right,
                                                   const char *name)
{
    return left && right ? anvil_opt_make_instr(ctx, op, type, left, right, name) : NULL;
}

/* left - right, as a negation of right where left is zero: the form every
 * target takes without materializing the zero. */
static inline anvil_instr_t *anvil_opt_make_difference(anvil_ctx_t *ctx, anvil_type_t *type, anvil_value_t *left, anvil_value_t *right, const char *name)
{
    if (left && right && anvil_opt_is_int_constant(left, 0))
        return anvil_opt_make_instr(ctx, ANVIL_OP_NEG, type, right, NULL, name);
    return anvil_opt_make_binary(ctx, ANVIL_OP_SUB, type, left, right, name);
}

/* Operations whose operands may swap (the comparisons included). */
static inline bool anvil_opt_commutative(anvil_op_t op)
{
    return anvil_op_has(op, ANVIL_OPF_COMMUTATIVE);
}

/* The first instruction from `instr` on that is not a PHI (NULL: none). */
static inline anvil_instr_t *anvil_opt_after_phis(anvil_instr_t *instr)
{
    while (instr && instr->op == ANVIL_OP_PHI)
        instr = instr->next;
    return instr;
}

/* Links a detached instruction into `position`'s block just before it.  An
 * instruction other than a PHI without a source location takes
 * `position`'s (doc/OPTIMIZATION.md, "Source locations"). */
static inline void anvil_opt_insert_before(anvil_instr_t *position, anvil_instr_t *instr)
{
    anvil_block_t *block = position->parent;
    if (!anvil_debug_loc_known(instr->loc) && instr->op != ANVIL_OP_PHI)
        instr->loc = position->loc;
    instr->parent = block;
    instr->owner_module = block->owner_module;
    if (instr->result)
        instr->result->owner_module = block->owner_module;
    instr->prev = position->prev;
    instr->next = position;
    if (position->prev)
        position->prev->next = instr;
    else
        block->first = instr;
    position->prev = instr;
}

/* Splits `gep` (gep T p, c..., a op b, its last index distributing:
 * anvil_memory_index_distributes) into gep E (gep T p, c..., first), rest,
 * E the element the last index steps over, the inner GEP placed before
 * `position`.  False only on allocation failure, the IR unchanged. */
static inline bool anvil_opt_split_gep(anvil_ctx_t *ctx, anvil_instr_t *gep, anvil_instr_t *position, anvil_value_t *first, anvil_value_t *rest)
{
    anvil_instr_t *base = anvil_instr_create(ctx, ANVIL_OP_GEP, gep->result->type, gep->result->name);
    bool ok = base && anvil_instr_copy_attributes(base, gep);
    for (size_t operand = 0; ok && operand + 1 < gep->num_operands; operand++)
        ok = anvil_instr_add_operand(base, gep->operands[operand]);
    if (!ok || !anvil_instr_add_operand(base, first))
        return false;
    anvil_opt_insert_before(position, base);
    gep->aux_type = gep->result->type->data.pointee;
    gep->operands[0] = base->result;
    gep->operands[1] = rest;
    gep->num_operands = 2;
    return true;
}

/* The conversion of an integer of `from` bits to one of `to` bits: a
 * truncation, a bitcast between types of one width (a change of
 * signedness), or an extension by `sign_extend`. */
static inline anvil_op_t anvil_opt_resize_op(unsigned from, unsigned to, bool sign_extend)
{
    return to < from ? ANVIL_OP_TRUNC : to == from ? ANVIL_OP_BITCAST : sign_extend ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT;
}

/* The comparison that holds exactly where `op` (with `pred` for FCMP)
 * does not; false for an opcode that is not a comparison. */
static inline bool anvil_opt_inverse_compare(anvil_op_t op, anvil_fcmp_pred_t pred, anvil_op_t *inverse_op, anvil_fcmp_pred_t *inverse_pred)
{
    static const anvil_fcmp_pred_t fcmp_inverse[] = {
        [ANVIL_FCMP_FALSE] = ANVIL_FCMP_TRUE, [ANVIL_FCMP_OEQ] = ANVIL_FCMP_UNE, [ANVIL_FCMP_OGT] = ANVIL_FCMP_ULE,
        [ANVIL_FCMP_OGE] = ANVIL_FCMP_ULT,    [ANVIL_FCMP_OLT] = ANVIL_FCMP_UGE, [ANVIL_FCMP_OLE] = ANVIL_FCMP_UGT,
        [ANVIL_FCMP_ONE] = ANVIL_FCMP_UEQ,    [ANVIL_FCMP_ORD] = ANVIL_FCMP_UNO, [ANVIL_FCMP_UEQ] = ANVIL_FCMP_ONE,
        [ANVIL_FCMP_UGT] = ANVIL_FCMP_OLE,    [ANVIL_FCMP_UGE] = ANVIL_FCMP_OLT, [ANVIL_FCMP_ULT] = ANVIL_FCMP_OGE,
        [ANVIL_FCMP_ULE] = ANVIL_FCMP_OGT,    [ANVIL_FCMP_UNE] = ANVIL_FCMP_OEQ, [ANVIL_FCMP_UNO] = ANVIL_FCMP_ORD,
        [ANVIL_FCMP_TRUE] = ANVIL_FCMP_FALSE,
    };
    *inverse_pred = pred;
    switch (op) {
    case ANVIL_OP_CMP_EQ: *inverse_op = ANVIL_OP_CMP_NE; return true;
    case ANVIL_OP_CMP_NE: *inverse_op = ANVIL_OP_CMP_EQ; return true;
    case ANVIL_OP_CMP_LT: *inverse_op = ANVIL_OP_CMP_GE; return true;
    case ANVIL_OP_CMP_GE: *inverse_op = ANVIL_OP_CMP_LT; return true;
    case ANVIL_OP_CMP_LE: *inverse_op = ANVIL_OP_CMP_GT; return true;
    case ANVIL_OP_CMP_GT: *inverse_op = ANVIL_OP_CMP_LE; return true;
    case ANVIL_OP_CMP_ULT: *inverse_op = ANVIL_OP_CMP_UGE; return true;
    case ANVIL_OP_CMP_UGE: *inverse_op = ANVIL_OP_CMP_ULT; return true;
    case ANVIL_OP_CMP_ULE: *inverse_op = ANVIL_OP_CMP_UGT; return true;
    case ANVIL_OP_CMP_UGT: *inverse_op = ANVIL_OP_CMP_ULE; return true;
    case ANVIL_OP_FCMP:
        if ((unsigned)pred > (unsigned)ANVIL_FCMP_TRUE)
            return false;
        *inverse_op = op;
        *inverse_pred = fcmp_inverse[pred];
        return true;
    default:
        return false;
    }
}

/* ---------------------------------------------------------------------------
 * Constant queries
 * ------------------------------------------------------------------------- */

static inline bool anvil_opt_is_const_int(const anvil_value_t *val)
{
    return val && val->kind == ANVIL_VAL_CONST_INT;
}

/* Constants are not interned: two integer constants of one type and value
 * are the same operand. */
static inline bool anvil_opt_same_operand(const anvil_value_t *left, const anvil_value_t *right)
{
    return left == right || (anvil_opt_is_const_int(left) && anvil_opt_is_const_int(right) && left->data.i == right->data.i &&
                             anvil_types_equal(left->type, right->type));
}

static inline bool anvil_opt_is_const_float(const anvil_value_t *val)
{
    return val && val->kind == ANVIL_VAL_CONST_FLOAT;
}

static inline int64_t anvil_opt_get_const_int(const anvil_value_t *val)
{
    return val->data.i;
}

static inline double anvil_opt_get_const_float(const anvil_value_t *val)
{
    return val->data.f;
}

static inline bool anvil_opt_is_zero(const anvil_value_t *val)
{
    if (anvil_opt_is_const_int(val))   return val->data.i == 0;
    if (anvil_opt_is_const_float(val)) return val->data.f == 0.0;
    return false;
}

/* The `bytes` (1 to 8) of an integer each holding `byte`: what a fill leaves there. */
static inline uint64_t anvil_opt_replicated_byte(uint8_t byte, unsigned bytes)
{
    return (UINT64_MAX / 0xFF >> (64 - 8 * bytes)) * byte;
}

/* The most accesses a block memory operation of a constant size becomes in
 * straight code: the lowering's chunks, SROA's slices of one operation
 * (more stay a block operation, a loop or a call: as values they would
 * outnumber the registers). */
enum { ANVIL_OPT_MEM_STRAIGHT_ACCESSES = 8 };

/* The widest scalar access a block memory operation takes apart into:
 * the target's word, 8 bytes at most, a power of two. */
static inline unsigned anvil_opt_mem_scalar_bytes(const anvil_arch_info_t *arch)
{
    unsigned word = (unsigned)arch->word_size;
    return word >= 8 ? 8 : word >= 4 ? 4 : word >= 2 ? 2 : 1;
}

/* Whether block memory operation `instr` touches no byte: a constant size of zero. */
static inline bool anvil_opt_mem_op_empty(const anvil_instr_t *instr)
{
    return anvil_op_is_mem(instr->op) && instr->num_operands == 3 && anvil_opt_is_zero(instr->operands[ANVIL_MEM_OPERAND_SIZE]);
}

/* Erases such an operation, a compare's result read as 0 (src/opt/mem_lower.c); false without memory for the 0. */
bool anvil_opt_erase_empty_mem_op(anvil_func_t *func, anvil_instr_t *instr);

static inline bool anvil_opt_is_one(const anvil_value_t *val)
{
    if (anvil_opt_is_const_int(val))   return val->data.i == 1;
    if (anvil_opt_is_const_float(val)) return val->data.f == 1.0;
    return false;
}

static inline bool anvil_opt_is_all_ones(const anvil_value_t *val)
{
    if (!anvil_opt_is_const_int(val) || !val->type) return false;

    unsigned bits;
    switch (val->type->kind) {
        case ANVIL_TYPE_I8:
        case ANVIL_TYPE_U8:  bits = 8;  break;
        case ANVIL_TYPE_I16:
        case ANVIL_TYPE_U16: bits = 16; break;
        case ANVIL_TYPE_I32:
        case ANVIL_TYPE_U32: bits = 32; break;
        case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U64: bits = 64; break;
        default: return false;
    }

    uint64_t value = val->type->is_signed ? (uint64_t)val->data.i
                                          : val->data.u;
    uint64_t mask = anvil_opt_width_mask(bits);
    return (value & mask) == mask;
}

/* The value the two-way branch ending `from` gives its condition on the
 * edge into `to`: 1 or 0, -1 when `from` ends in no such branch to `to`. */
static inline int anvil_opt_branch_outcome(const anvil_block_t *from, const anvil_block_t *to)
{
    const anvil_instr_t *term = from ? from->last : NULL;
    if (!term || term->op != ANVIL_OP_BR_COND || !term->num_operands || term->true_block == term->false_block)
        return -1;
    return term->true_block == to ? 1 : term->false_block == to ? 0 : -1;
}

/* What CTPOP, CTLZ, CTTZ and BSWAP compute on the low `bits` of `value`
 * (bits <= 64; BSWAP 16, 32 or 64): a zero counts its width. */
static inline uint64_t anvil_opt_bit_operation(anvil_op_t op, uint64_t value, unsigned bits)
{
    uint64_t result = 0;
    value &= anvil_opt_width_mask(bits);
    switch (op) {
    case ANVIL_OP_CTPOP:
        for (; value; value &= value - 1)
            result++;
        return result;
    case ANVIL_OP_CTLZ:
        for (unsigned bit = bits; bit-- > 0 && !(value >> bit & 1);)
            result++;
        return result;
    case ANVIL_OP_CTTZ:
        for (unsigned bit = 0; bit < bits && !(value >> bit & 1); bit++)
            result++;
        return result;
    case ANVIL_OP_BSWAP:
        for (unsigned byte = 0; byte < bits / 8; byte++)
            result |= (value >> (8 * byte) & 0xff) << (bits - 8 - 8 * byte);
        return result;
    default:
        return value;
    }
}

/* The high half of the 2*bits-bit product of a and b (their low `bits`,
 * bits <= 64; signed or unsigned): what UMULH/SMULH compute. */
static inline uint64_t anvil_opt_mul_high(uint64_t a, uint64_t b, unsigned bits, bool is_signed)
{
    uint64_t mask = anvil_opt_width_mask(bits);
    /* Up to 32 bits the whole product fits: an unsigned one in 64 bits, a
     * signed one (at most 2^62 in magnitude) in int64_t. */
    if (bits <= 32 && !is_signed)
        return (((a & mask) * (b & mask)) >> bits) & mask;
    if (bits <= 32)
        return (uint64_t)((anvil_opt_sign_extend(a, bits) * anvil_opt_sign_extend(b, bits)) >> bits) & mask;
    uint64_t al = a & 0xffffffffu, ah = a >> 32, bl = b & 0xffffffffu, bh = b >> 32;
    uint64_t low = al * bl, middle1 = ah * bl, middle2 = al * bh;
    uint64_t carry = ((low >> 32) + (middle1 & 0xffffffffu) + (middle2 & 0xffffffffu)) >> 32;
    uint64_t high = ah * bh + (middle1 >> 32) + (middle2 >> 32) + carry;
    /* A negative operand contributes -2^64 times the other one. */
    if (is_signed)
        high -= ((int64_t)a < 0 ? b : 0) + ((int64_t)b < 0 ? a : 0);
    return high;
}

/* Whether an operation's only effect on the floating-point environment may
 * be ignored (anvil_func_fp_environment_free). */
static inline bool anvil_opt_fp_environment_free(const anvil_instr_t *instr)
{
    return anvil_op_has(instr->op, ANVIL_OPF_FP_ENV) && anvil_func_fp_environment_free(instr->parent ? instr->parent->parent : NULL);
}

/* Whether an operation's effect on the floating-point environment (the
 * flags it raises, the rounding mode it reads, a trap) must be kept: it
 * touches the environment and its function reads it.  A hexadecimal FP
 * compare touches nothing: that format has no NaN to raise the invalid
 * exception on. */
static inline bool anvil_opt_fp_environment_effect(const anvil_instr_t *instr)
{
    if (!anvil_op_has(instr->op, ANVIL_OPF_FP_ENV) || anvil_opt_fp_environment_free(instr))
        return false;
    const anvil_func_t *func = instr->parent ? instr->parent->parent : NULL;
    return instr->op != ANVIL_OP_FCMP || !anvil_func_fp_hexadecimal(func);
}

/* Instructions without effects: they cannot trap, touch memory or the
 * floating-point environment (or the function ignores it).  Moving one to
 * every path that already runs it (sinking into successors, copying a
 * loop's iterations) is safe. */
static inline bool anvil_opt_pure(const anvil_instr_t *instr)
{
    switch (instr->op) {
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
    case ANVIL_OP_MUL:
    case ANVIL_OP_UMULH:
    case ANVIL_OP_SMULH:
    case ANVIL_OP_NEG:
    case ANVIL_OP_ABS:
    case ANVIL_OP_AND:
    case ANVIL_OP_OR:
    case ANVIL_OP_XOR:
    case ANVIL_OP_NOT:
    case ANVIL_OP_SHL:
    case ANVIL_OP_SHR:
    case ANVIL_OP_SAR:
    case ANVIL_OP_ROTL:
    case ANVIL_OP_CTPOP:
    case ANVIL_OP_CTLZ:
    case ANVIL_OP_CTTZ:
    case ANVIL_OP_BSWAP:
    case ANVIL_OP_SMIN:
    case ANVIL_OP_SMAX:
    case ANVIL_OP_UMIN:
    case ANVIL_OP_UMAX:
    case ANVIL_OP_CMP_EQ:
    case ANVIL_OP_CMP_NE:
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_LE:
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_GE:
    case ANVIL_OP_CMP_ULT:
    case ANVIL_OP_CMP_ULE:
    case ANVIL_OP_CMP_UGT:
    case ANVIL_OP_CMP_UGE:
    case ANVIL_OP_SELECT:
    case ANVIL_OP_TRUNC:
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_SEXT:
    case ANVIL_OP_BITCAST:
    case ANVIL_OP_PTRTOINT:
    case ANVIL_OP_INTTOPTR:
    case ANVIL_OP_GEP:
    case ANVIL_OP_STRUCT_GEP:
    case ANVIL_OP_FNEG:
    case ANVIL_OP_FABS:
        return true;
    default:
        return anvil_op_has(instr->op, ANVIL_OPF_FP_ENV) && !anvil_opt_fp_environment_effect(instr);
    }
}

/* Pure instructions that may also run where the code did not run them
 * (hoisted out of a loop, ahead of a branch): no operand makes them
 * undefined.  A shift count at or above the width is undefined behaviour,
 * so only a constant one below it qualifies. */
static inline bool anvil_opt_speculatable(const anvil_instr_t *instr)
{
    if (!anvil_opt_pure(instr))
        return false;
    if (instr->op != ANVIL_OP_SHL && instr->op != ANVIL_OP_SHR && instr->op != ANVIL_OP_SAR)
        return true;
    anvil_type_t *type = instr->num_operands == 2 ? instr->operands[0]->type : NULL;
    anvil_type_t *lane = type ? anvil_type_vector_element(type) : NULL;
    return type && anvil_opt_is_const_int(instr->operands[1]) &&
           (uint64_t)instr->operands[1]->data.i < (uint64_t)anvil_type_bit_width(lane ? lane : type);
}

/* Whether `bits` is one power of two 2^shift. */
static inline bool anvil_opt_power_of_two_bits(uint64_t bits, int *shift)
{
    if (bits == 0 || (bits & (bits - 1)) != 0)
        return false;
    int s = 0;
    while ((bits >> s) != 1)
        s++;
    *shift = s;
    return true;
}

/* Whether base + index * `bytes` folds into an access of any width on the
 * target (anvil_arch_info_t.index_scales: bit k for 2^k). */
static inline bool anvil_opt_index_scale_folds(const anvil_arch_info_t *arch, uint64_t bytes)
{
    int shift;
    return arch && anvil_opt_power_of_two_bits(bytes, &shift) && shift < (int)(CHAR_BIT * sizeof(arch->index_scales)) && ((arch->index_scales >> shift) & 1);
}

/* Whether `value` is an integer constant whose bits, in its type's width,
 * are one power of two 2^shift. */
static inline bool anvil_opt_power_of_two(anvil_value_t *value, int *shift)
{
    if (!value || value->kind != ANVIL_VAL_CONST_INT || !value->type || !shift)
        return false;
    unsigned bits;
    switch (value->type->kind) {
        case ANVIL_TYPE_I8:
        case ANVIL_TYPE_U8:  bits = 8;  break;
        case ANVIL_TYPE_I16:
        case ANVIL_TYPE_U16: bits = 16; break;
        case ANVIL_TYPE_I32:
        case ANVIL_TYPE_U32: bits = 32; break;
        case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U64: bits = 64; break;
        default: return false;
    }
    return anvil_opt_power_of_two_bits(anvil_const_int_unsigned_value(value) & anvil_opt_width_mask(bits), shift);
}

/* The vector widths, in bytes, a vectorizer weighs for `element` lanes,
 * narrowest first: powers of two holding two lanes or more, up to the
 * target's preferred width (anvil_vector_preferred_bytes) and the IR's
 * lane limit.  Start with *bytes at 0; false once past the last. */
static inline bool anvil_opt_next_vector_width(anvil_ctx_t *ctx, anvil_type_t *element, size_t *bytes)
{
    size_t size = element ? element->size : 0;
    if (!size || (size & (size - 1)))
        return false;
    *bytes = *bytes ? *bytes * 2 : 2 * size;
    return *bytes / size <= ANVIL_VECTOR_MAX_LANES && *bytes <= anvil_vector_preferred_bytes(ctx, element);
}

/* ---------------------------------------------------------------------------
 * Typed-constant constructors (wrap the context-based builder API).
 * ------------------------------------------------------------------------- */

static inline anvil_value_t *anvil_opt_make_const_int(anvil_ctx_t *ctx,
                                                      const anvil_type_t *type,
                                                      int64_t value)
{
    if (!type) return NULL;
    switch (type->kind) {
        case ANVIL_TYPE_I8:  return anvil_const_i8(ctx,  (int8_t)value);
        case ANVIL_TYPE_I16: return anvil_const_i16(ctx, (int16_t)value);
        case ANVIL_TYPE_I32: return anvil_const_i32(ctx, (int32_t)value);
        case ANVIL_TYPE_I64: return anvil_const_i64(ctx, value);
        case ANVIL_TYPE_U8:  return anvil_const_u8(ctx,  (uint8_t)value);
        case ANVIL_TYPE_U16: return anvil_const_u16(ctx, (uint16_t)value);
        case ANVIL_TYPE_U32: return anvil_const_u32(ctx, (uint32_t)value);
        case ANVIL_TYPE_U64: return anvil_const_u64(ctx, (uint64_t)value);
        default: return NULL;
    }
}

/* A GEP index of `offset` elements (negative: below the base) as a signed
 * constant of the width of the index type `type`: in an unsigned type a
 * negative offset reads as a huge one, a byte offset the verifier rejects. */
static inline anvil_value_t *anvil_opt_make_gep_offset(anvil_ctx_t *ctx, const anvil_type_t *type, int64_t offset)
{
    if (!type || !anvil_type_is_integer((anvil_type_t *)type))
        return NULL;
    return anvil_opt_make_const_int(ctx, anvil_type_int_of_width(ctx, anvil_type_bit_width(type), true), offset);
}

/* How a copy of instructions maps the originals' operands and blocks
 * (inlining, loop unrolling, sinking into branches): NULL when the
 * original has no copy where one is needed. */
typedef anvil_value_t *(*anvil_opt_map_value_fn)(void *state, anvil_value_t *value);
typedef anvil_block_t *(*anvil_opt_map_block_fn)(void *state, anvil_block_t *block);

/* Fills `copy`, made for `original` (its opcode or a replacement), with the
 * original's operands through map_value and its branch targets, PHI
 * incoming blocks and switch blocks through map_block (NULL: the original
 * names none).  False when a mapping gives NULL for something the original
 * names, or an allocation fails. */
static inline bool anvil_opt_fill_copy(anvil_ctx_t *ctx, anvil_instr_t *copy, const anvil_instr_t *original, anvil_opt_map_value_fn map_value,
                                       anvil_opt_map_block_fn map_block, void *state)
{
    if (!anvil_instr_reserve_operands(copy, original->num_operands))
        return false;
    for (size_t operand = 0; operand < original->num_operands; operand++) {
        if (!(copy->operands[operand] = map_value(state, original->operands[operand])))
            return false;
    }
    copy->num_operands = original->num_operands;
    if (!map_block)
        return !original->true_block && !original->false_block && !original->num_phi_incoming && !original->num_switch_cases;
    copy->true_block = original->true_block ? map_block(state, original->true_block) : NULL;
    copy->false_block = original->false_block ? map_block(state, original->false_block) : NULL;
    if ((original->true_block && !copy->true_block) || (original->false_block && !copy->false_block))
        return false;
    if (original->num_phi_incoming) {
        if (!(copy->phi_blocks = anvil_ctx_calloc(ctx, original->num_phi_incoming, sizeof(*copy->phi_blocks))))
            return false;
        copy->num_phi_incoming = copy->phi_capacity = original->num_phi_incoming;
        for (size_t incoming = 0; incoming < original->num_phi_incoming; incoming++) {
            if (!(copy->phi_blocks[incoming] = map_block(state, original->phi_blocks[incoming])))
                return false;
        }
    }
    if (original->num_switch_cases) {
        if (!(copy->switch_blocks = anvil_ctx_calloc(ctx, original->num_switch_cases, sizeof(*copy->switch_blocks))))
            return false;
        copy->num_switch_cases = copy->switch_capacity = original->num_switch_cases;
        for (size_t entry = 0; entry < original->num_switch_cases; entry++) {
            if (!(copy->switch_blocks[entry] = map_block(state, original->switch_blocks[entry])))
                return false;
        }
    }
    return true;
}

/* A copy of `original` (opcode, type, name, attributes) filled as
 * anvil_opt_fill_copy fills one, not yet in a block; NULL on failure. */
static inline anvil_instr_t *anvil_opt_clone_instr(anvil_ctx_t *ctx, const anvil_instr_t *original, anvil_opt_map_value_fn map_value,
                                                   anvil_opt_map_block_fn map_block, void *state)
{
    anvil_type_t *type = original->result ? original->result->type : ctx->type_void;
    anvil_instr_t *copy = anvil_instr_create(ctx, original->op, type, original->result ? original->result->name : NULL);
    if (!copy || !anvil_instr_copy_attributes(copy, original) || !anvil_opt_fill_copy(ctx, copy, original, map_value, map_block, state))
        return NULL;
    return copy;
}

static inline anvil_value_t *anvil_opt_make_const_float(anvil_ctx_t *ctx,
                                                        const anvil_type_t *type,
                                                        double value)
{
    if (!type) return NULL;
    switch (type->kind) {
        case ANVIL_TYPE_F32: return anvil_const_f32(ctx, (float)value);
        case ANVIL_TYPE_F64: return anvil_const_f64(ctx, value);
        default: return NULL;
    }
}

/* The integer operations with an identity, all associative and
 * commutative modulo 2^n: 0 for ADD, OR and XOR, 1 for MUL, all ones for
 * AND.  False for any other operation. */
static inline bool anvil_opt_integer_identity(anvil_op_t op, int64_t *value)
{
    switch (op) {
    case ANVIL_OP_ADD:
    case ANVIL_OP_OR:
    case ANVIL_OP_XOR:
        *value = 0;
        return true;
    case ANVIL_OP_MUL:
        *value = 1;
        return true;
    case ANVIL_OP_AND:
        *value = -1;
        return true;
    default:
        return false;
    }
}

/* The identity of `op` over `type`, where a reduction or an accumulator
 * starts: anvil_opt_integer_identity's (an i1's all ones is 1), or -0.0
 * for FADD (x + -0.0 is x, a zero's sign included); NULL for any other
 * operation. */
static inline anvil_value_t *anvil_opt_identity(anvil_ctx_t *ctx, anvil_op_t op, const anvil_type_t *type)
{
    if (op == ANVIL_OP_FADD)
        return anvil_opt_make_const_float(ctx, type, -0.0);
    int64_t value;
    if (!anvil_opt_integer_identity(op, &value))
        return NULL;
    if (type && type->kind == ANVIL_TYPE_I1)
        return anvil_const_i1(ctx, value != 0);
    return anvil_opt_make_const_int(ctx, type, value);
}

/* ---------------------------------------------------------------------------
 * Use replacement.
 *
 * Previously five slightly different copies existed across passes.  The
 * canonical helper below covers every current call-site:
 *
 *   anvil_opt_replace_uses_in_func: rewrite every operand equal to old_val
 *     across every instruction of every block. Safe whenever new_val
 *     dominates every use of old_val (the common case when new_val replaces
 *     old_val at a fold/propagate site).
 * ------------------------------------------------------------------------- */

/* An internal global a pass creates, named `name` or, when a symbol of the
 * module has that name (a pass run again on the same code), `name`.N with
 * the first N free. */
static inline anvil_value_t *anvil_opt_add_internal_global(anvil_module_t *mod, const char *name, anvil_type_t *type)
{
    char unique[192];
    snprintf(unique, sizeof(unique), "%s", name);
    for (unsigned n = 1; anvil_module_lookup_symbol(mod, unique); n++)
        snprintf(unique, sizeof(unique), "%s.%u", name, n);
    return type ? anvil_module_add_global(mod, unique, type, ANVIL_LINK_INTERNAL) : NULL;
}

/* The operand references to `value` in `func`, counted up to `limit`. */
static inline size_t anvil_opt_count_readers(const anvil_func_t *func, const anvil_value_t *value, size_t limit)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block && count < limit; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr && count < limit; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands; operand++)
                count += instr->operands[operand] == value;
    return count;
}

static inline int anvil_opt_replace_uses_in_func(anvil_func_t *func,
                                                 anvil_value_t *old_val,
                                                 anvil_value_t *new_val)
{
    int count = 0;
    if (!func || !old_val) return 0;

    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_NOP) continue;
            for (size_t i = 0; i < instr->num_operands; i++) {
                if (instr->operands[i] == old_val) {
                    instr->operands[i] = new_val;
                    count++;
                }
            }
        }
    }
    return count;
}

/* The instructions reading each instruction result of a function, for a
 * pass that replaces many values: anvil_opt_uses_replace rewrites only the
 * readers of the value it replaces, as anvil_opt_replace_uses_in_func does
 * after a walk of the whole function.  An instruction the pass inserts,
 * or whose operands it sets other than through the index, is registered
 * with anvil_opt_uses_add_reader.  Out of memory (the context's error is
 * set), the index empties itself and each replacement walks the function
 * (use_index.c). */
typedef struct {
    anvil_func_t *func;
    anvil_ctx_t *ctx;
    struct anvil_opt_uses_entry *entries;
    size_t capacity;
    size_t used;
    struct anvil_opt_uses_node *nodes;
    size_t count;
    size_t node_capacity;
} anvil_opt_uses_t;

void anvil_opt_uses_build(anvil_opt_uses_t *uses, anvil_func_t *func);
void anvil_opt_uses_add_reader(anvil_opt_uses_t *uses, anvil_instr_t *reader);
int anvil_opt_uses_replace(anvil_opt_uses_t *uses, anvil_value_t *old_val, anvil_value_t *new_val);
/* The next instruction listed as a reader of `value`, in the order the
 * index met them (`*cursor` 0 at the start), passing over those erased
 * since; NULL after the last.  `*indexed` tells whether the index holds the
 * readers: when it does not, NULL at once, and the caller walks the
 * function. */
anvil_instr_t *anvil_opt_uses_next_reader(const anvil_opt_uses_t *uses, const anvil_value_t *value, size_t *cursor, bool *indexed);
void anvil_opt_uses_destroy(anvil_opt_uses_t *uses);

/* The width of an integer value, 0 for any other. */
static inline unsigned anvil_opt_int_width(const anvil_value_t *value)
{
    return value && anvil_type_is_integer(value->type) ? anvil_type_bit_width(value->type) : 0;
}

/* The magnitude of `value` as an unsigned integer (INT64_MIN's included). */
static inline uint64_t anvil_opt_magnitude(int64_t value)
{
    return value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
}

/* Whether the low n bits of `op`'s result depend only on the low n bits
 * of its operands (of the shifted value, for a shift left): add, sub, mul,
 * negation and the bitwise operations. */
static inline bool anvil_opt_low_bits_from_low(anvil_op_t op)
{
    switch (op) {
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
    case ANVIL_OP_MUL:
    case ANVIL_OP_NEG:
    case ANVIL_OP_AND:
    case ANVIL_OP_OR:
    case ANVIL_OP_XOR:
    case ANVIL_OP_NOT:
    case ANVIL_OP_SHL:
        return true;
    default:
        return false;
    }
}

/* The bits of the target's word, its integer registers' width (0: not
 * known); a wider integer is a register pair. */
static inline unsigned anvil_opt_word_bits(anvil_ctx_t *ctx)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    return arch && arch->word_size > 0 ? (unsigned)arch->word_size * 8 : 0;
}

/* Whether integers of `type` take more than one of the target's words. */
static inline bool anvil_opt_wider_than_word(anvil_ctx_t *ctx, anvil_type_t *type)
{
    unsigned word = anvil_opt_word_bits(ctx);
    return word && type && anvil_type_is_integer(type) && anvil_type_bit_width(type) > word;
}

/* Whether every call of `func` runs this body (anvil_symbol_binds_locally). */
static inline bool anvil_opt_definition_final(const anvil_func_t *func)
{
    return anvil_symbol_binds_locally(func->owner_ctx, func->value);
}

/* Facts of an integer value (value_facts.c): the bits known zero and known
 * one and its unsigned and signed bounds within its width (umin to umax,
 * smin to smax), each part tightened by the others.  Facts with a bound
 * above the other or a bit known both zero and one are empty: a value
 * that cannot occur where it is asked about (a path that cannot run). */
typedef struct {
    uint64_t zero;
    uint64_t one;
    uint64_t umin;
    uint64_t umax;
    int64_t smin;
    int64_t smax;
} anvil_int_facts_t;

/* The facts of every integer value of a function: an optimistic sparse
 * solution over its SSA graph in reverse postorder (PHIs widen at loops
 * so it ends, then narrowing sweeps recover what widening lost), each
 * instruction's facts computed from its operands' facts where it runs.
 * Those are refined by the guards dominating its block: the only edge
 * into a block from outside the region it dominates holds its branch's
 * condition (a compare, an AND, OR or negation of them, a value compared
 * through added constants, extensions or a mask) or a switch case. */
typedef struct anvil_value_facts anvil_value_facts_t;

/* Solves the facts of `func`; NULL when out of memory.  While they are
 * queried the CFG must stay as `cfg` describes it and every instruction
 * `uses` lists must stay in place: an instruction may be rewritten into
 * one computing the same value (its readers may read an equal value
 * instead), never erased or moved. */
anvil_value_facts_t *anvil_opt_value_facts(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_opt_cfg_t *cfg);
/* The same facts for `queries` alone, solving only the values they read
 * (operands, and the conditions of the guards and of the edges into a
 * PHI's block that refine them); every other value is unknown, so a
 * query's facts on an edge are refined as fully only when the condition
 * of that edge's branch is a query too. */
anvil_value_facts_t *anvil_opt_value_facts_for(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_opt_cfg_t *cfg, const anvil_value_t *const *queries,
                                               size_t count);
void anvil_opt_value_facts_destroy(anvil_value_facts_t *facts);
/* `value`'s facts wherever it is defined (a constant's exactly, a
 * parameter or non-instruction nothing). */
anvil_int_facts_t anvil_opt_facts_of(const anvil_value_facts_t *facts, const anvil_value_t *value);
/* Its facts where `block` runs, refined by the guards that dominate it. */
anvil_int_facts_t anvil_opt_facts_at(const anvil_value_facts_t *facts, const anvil_value_t *value, const anvil_block_t *block);
/* Its facts on the edge from `from` into `to`: where `from` runs, refined
 * by the branch or switch case taking that edge. */
anvil_int_facts_t anvil_opt_facts_on_edge(const anvil_value_facts_t *facts, const anvil_value_t *value, const anvil_block_t *from, const anvil_block_t *to);
/* The facts of `instr`'s result computed from its operands' facts where
 * `block` (a block its definition dominates) runs. */
anvil_int_facts_t anvil_opt_facts_evaluate_at(const anvil_value_facts_t *facts, const anvil_instr_t *instr, const anvil_block_t *block);
/* `facts` of `value` narrowed by `condition` being `outcome`. */
anvil_int_facts_t anvil_opt_facts_refine(const anvil_value_facts_t *facts, anvil_int_facts_t value_facts, const anvil_value_t *value,
                                         const anvil_value_t *condition, bool outcome);
/* Whether every exact result of integer add, sub or mul `op` of values
 * with these facts lies in the range of a `width`-bit type of that
 * signedness (what the no-wrap flag asserts). */
bool anvil_opt_facts_exact(anvil_op_t op, anvil_int_facts_t left, anvil_int_facts_t right, unsigned width, bool is_unsigned);
/* Whether integer compare `op` of values with these facts holds always
 * (1) or never (0); -1 when the facts do not decide it. */
int anvil_opt_facts_decide(anvil_op_t op, anvil_int_facts_t left, anvil_int_facts_t right);
anvil_int_facts_t anvil_opt_facts_constant(uint64_t value, unsigned width);
bool anvil_opt_facts_is_constant(anvil_int_facts_t facts, uint64_t *value);

/* What a load of `type` at `address` reads from the value an earlier
 * access (a load, a store or a block fill, not volatile) left in memory,
 * with nothing between them changing it: the access's value when it covers
 * the load exactly with the same type, an integer access's bytes the
 * integer load covers (anvil_memory_within), `shift` bits up in the value
 * by the target's byte order, or, `replicate`, a fill's constant byte in
 * every byte of an integer load it covers.  The one forwarding rule of
 * store-load propagation and load elimination (load_elim.c). */
typedef struct {
    anvil_value_t *value;
    anvil_type_t *type;
    unsigned shift;
    bool replicate;
} anvil_opt_forward_t;

/* The most instructions anvil_opt_forward_build makes: a shift, then a
 * truncation or a bitcast to the load's signedness. */
#define ANVIL_OPT_FORWARD_STEPS 2

bool anvil_opt_forward_plan(anvil_ctx_t *ctx, const anvil_instr_t *access, const anvil_value_t *address, anvil_type_t *type, anvil_opt_forward_t *plan);
/* The load's value: the access's value itself, a constant, or the last of
 * the *count detached instructions put in `steps` (to be linked in that
 * order where the access's value is available); NULL when an allocation
 * fails. */
anvil_value_t *anvil_opt_forward_build(anvil_ctx_t *ctx, const anvil_opt_forward_t *plan, anvil_instr_t **steps, size_t *count);

/* The demanded bits of every integer value of a function: the bits of it
 * some reader observes, solved backward from the readers that observe
 * whole values (stores, calls, returns, compares, divisions, addresses):
 * an AND reads what the other operand's facts do not clear, a shift by a
 * constant moves the demand, an add, sub, mul or negation reads every bit
 * up to the highest demanded one, an extension or truncation the bits it
 * keeps.  `uses` must stay unchanged while it is queried. */
typedef struct anvil_demanded_bits anvil_demanded_bits_t;

anvil_demanded_bits_t *anvil_opt_demanded_bits(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_value_facts_t *facts);
void anvil_opt_demanded_bits_destroy(anvil_demanded_bits_t *bits);
/* The bits of `value` its readers observe (all for a value the function
 * does not define). */
uint64_t anvil_opt_demanded(const anvil_demanded_bits_t *bits, const anvil_value_t *value);

anvil_func_t **anvil_opt_call_order(anvil_module_t *module);
/* Sets each function's call_cycle: a member of a cycle of direct calls (a
 * strongly connected component of more than one function, or one calling
 * itself) or not; false when it cannot allocate.  Inlining adds no path
 * between functions, so the marks hold while it runs; a pass of the same
 * run that turns an indirect call direct (a constant function pointer
 * folded) may close a cycle the marks miss, and the inliner then expands
 * it until its size limit, once: the next run marks it.
 * anvil_opt_call_facts_clear resets the marks to unknown. */
bool anvil_opt_call_cycles(anvil_module_t *module);
/* Sets `func`'s effects_ruled_out to the effects its body cannot have
 * (call_effects.c), none for a definition another may replace; false when
 * it cannot allocate (the facts stay none). */
bool anvil_opt_infer_call_effects(anvil_func_t *func);
/* The effects (ANVIL_EFFECT_*) one instruction may have where it runs: a
 * call's as its caller's, an access's by its memory and whether it may
 * fault, a division's trap unless its divisor is a constant that cannot
 * trap, and an operation undefined for some operands as a trap. */
unsigned anvil_opt_instruction_effects(const anvil_instr_t *instr);
/* Whether two pure operations compute one value, the key common
 * subexpression elimination compares (operation, types, operands; the
 * no-wrap flags are not part of it). */
bool anvil_opt_same_expression(const anvil_instr_t *left, const anvil_instr_t *right);

/* Whether control may leave the function at `instr` with memory as it stands, for a handler or a caller to see: a
 * trap or a fault, an unwind, a call that never returns, an observable effect (anvil_opt_instruction_effects), a
 * floating-point exception where it is kept (anvil_opt_fp_environment_effect), or a stack allocation that may overflow. */
static inline bool anvil_opt_may_leave(const anvil_instr_t *instr)
{
    return (anvil_opt_instruction_effects(instr) & ANVIL_OPT_CALL_ESCAPES) || anvil_opt_fp_environment_effect(instr) ||
           instr->op == ANVIL_OP_ALLOCA;
}

/* Forgets what a module run learnt of its functions: the cycle marks and
 * the effects ruled out, which hold only for the bodies it optimized. */
void anvil_opt_call_facts_clear(anvil_module_t *module);
/* Sets `*reaches` to whether `from` calls `to`, directly or through other
 * direct calls (`from` == `to`: whether it lies on a cycle); false when the
 * analysis cannot allocate. */
bool anvil_opt_calls_reach(const anvil_func_t *from, const anvil_func_t *to, bool *reaches);
/* Whether `value` (an initializer, or a part of one) names `target`. */
bool anvil_opt_initializer_names(const anvil_value_t *value, const anvil_value_t *target);
/* Whether every reference to `func` in the module is the callee of a direct
 * call (in convention *cc when cc is given): no other operand and no
 * initializer names it.  *calls (when given) receives their number. */
bool anvil_opt_direct_calls(const anvil_module_t *mod, const anvil_func_t *func, const anvil_cc_t *cc, size_t *calls);

/* Code generation preparation: a by-value aggregate the target moves in
 * registers (anvil_ctx_aggregate_register_parts) is copied part by part
 * between the target's object and one of the function's own at the call
 * or function boundary, so that SROA splits the latter
 * (aggregate_registers.c).  *changed when a copy was made; false when an
 * allocation fails. */
bool anvil_opt_aggregate_registers(anvil_func_t *func, bool *changed);

#endif /* ANVIL_OPT_UTILS_H */
