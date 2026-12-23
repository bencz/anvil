/*
 * ANVIL - Preparation of optimized IR for code generation
 *
 * Runs after the optimization pipeline (whose CSE/GVN would merge what it
 * duplicates), before a backend lowers the module.
 *
 * Late loop strength reduction (anvil_opt_loop_strength_late): pointer
 * streams for targets whose accesses advance their own base, once the
 * loop vectorizer, which wants base[i], is done.  Where streams were made
 * and LICM is enabled, the whole LICM pass runs again over the function
 * (hoisting, address splits and swaps, scalar promotion), and DCE after it.
 *
 * Address sinking: a GEP whose loads and stores sit in other blocks than
 * the GEP itself is recomputed in each of those blocks.  A backend folds
 * address arithmetic into the accesses of its own block only (MachineIR
 * has no dominance), so an address shared across blocks would otherwise
 * stay a computed register on every path, and the access through it
 * unfolded.  In SSA the GEP's operands dominate every block using it, so
 * the copy is always valid.  An index that is an integer extension from
 * another block is recomputed along with it, so that each block's address
 * can absorb its own extension (a target with extending index modes).
 *
 * Where the CPU multiplies slower than it shifts and subtracts, x * (2^k
 * - 1) becomes (x << k) - x (decompose_multiplies).  On targets whose
 * selects take registers only and whose adds of a constant write any
 * register, an add of a select of two constants adds each constant before
 * selecting (spread_constant_adds).  An order of x >> k against a
 * constant compares x against the constant moved left, where the compare
 * holds that constant and the shift has no other readers
 * (compare_unshifted), and an extension of x < 0 is x's sign bit shifted
 * down (shift_sign_tests).
 *
 * A call in return position whose block branches to a block that only
 * returns gets a return of its own (return_after_calls), for the back end
 * to make it a sibling call.
 *
 * An OR of a field shifted into place (by a constant, perhaps masked
 * after) and a value that is not reads the other value first
 * (order_inserts): a two-address target then writes the result over it,
 * the register a bit-field insert of the field writes (rotate_mask.h).
 *
 * Last, from value facts (doc/OPTIMIZATION.md), a sign extension of a
 * value known non-negative where it runs becomes a zero extension, and
 * leading and trailing counts whose count of zero is never read are marked
 * (operand_nonzero: the operand's facts exclude zero, or every reader is a
 * select taking the count only where its condition does) for the backends
 * to count without the zero case; then narrow signed loads whose sign no
 * reader observes are marked (sign_unobserved) for the backends to load
 * zero-extended, so a load whose extension became a zero extension loads
 * zero-extended.  The marks are computed here, after the optimizer,
 * because a pass that rewrote or removed the guarding test or select would
 * void them; the extension waits for the loop passes, which read one
 * matching its source's signedness.
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "loop_utils.h"

#include <stdint.h>
#include <stdlib.h>

typedef struct {
    anvil_instr_t *gep;
    anvil_instr_t *user;
    size_t operand;
} sink_use_t;

typedef struct {
    anvil_value_t **keys;
    size_t *uses;   /* every operand reference to the GEP */
    size_t capacity;
} gep_table_t;

static size_t gep_slot(const gep_table_t *table, const anvil_value_t *value)
{
    size_t slot = (size_t)anvil_hash_mix64((uintptr_t)value) & (table->capacity - 1);
    while (table->keys[slot] && table->keys[slot] != value)
        slot = (slot + 1) & (table->capacity - 1);
    return slot;
}

static bool is_address(const anvil_instr_t *instr)
{
    return (instr->op == ANVIL_OP_GEP || instr->op == ANVIL_OP_STRUCT_GEP) && instr->result;
}

/* Operand `operand` of `user` is the address it accesses. */
static bool accesses_through(const anvil_instr_t *user, size_t operand)
{
    return (user->op == ANVIL_OP_LOAD && operand == 0) || (user->op == ANVIL_OP_STORE && operand == 1);
}

enum { SINK_BASE_DEPTH = 4 };

/* A copy of `gep` ahead of `first` in `block`: an index extended in another
 * block, and a base GEP of `gep`'s own block that only `gep` reads (an
 * address split in two there), are recomputed with it, so the block's
 * accesses fold the whole address; a base computed elsewhere (before a
 * loop, say) or shared by other addresses stays one register.  NULL only
 * on allocation failure (what was inserted is unread). */
static anvil_instr_t *copy_address(anvil_ctx_t *ctx, gep_table_t *table, anvil_instr_t *gep, anvil_block_t *block, anvil_instr_t *first,
                                   unsigned depth)
{
    anvil_instr_t *copy = anvil_instr_create(ctx, gep->op, gep->result->type, gep->result->name);
    if (!copy)
        return NULL;
    for (size_t operand = 0; operand < gep->num_operands; operand++) {
        anvil_value_t *value = gep->operands[operand];
        anvil_instr_t *source = value && value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
        size_t source_slot = source ? gep_slot(table, source->result) : 0;
        bool only_reader = source && table->keys[source_slot] == source->result && table->uses[source_slot] == 1;
        if (operand == 0 && only_reader && is_address(source) && source->parent == gep->parent && source->parent != block && depth < SINK_BASE_DEPTH) {
            anvil_instr_t *base = copy_address(ctx, table, source, block, first, depth + 1);
            if (!base)
                return NULL;
            value = base->result;
        } else if (operand > 0 && source && (source->op == ANVIL_OP_SEXT || source->op == ANVIL_OP_ZEXT) && source->parent != block &&
                   source->num_operands == 1) {
            anvil_instr_t *widened = anvil_instr_create(ctx, source->op, source->result->type, source->result->name);
            if (!widened || !anvil_instr_add_operand(widened, source->operands[0]))
                return NULL;
            anvil_opt_insert_before(first, widened);
            value = widened->result;
        }
        if (!anvil_instr_add_operand(copy, value))
            return NULL;
        /* A GEP the copy reads stays (erase_unread counts its readers). */
        size_t slot = value ? gep_slot(table, value) : 0;
        if (value && table->keys[slot] == value && table->uses[slot] != SIZE_MAX)
            table->uses[slot]++;
    }
    copy->aux_type = gep->aux_type;
    anvil_opt_insert_before(first, copy);
    return copy;
}

/* Erases `gep` once nothing reads it, then a GEP base only it read. */
static void erase_unread(gep_table_t *table, anvil_instr_t *gep)
{
    for (unsigned depth = 0; gep && gep->parent && depth <= SINK_BASE_DEPTH; depth++) {
        size_t slot = gep_slot(table, gep->result);
        if (table->keys[slot] != gep->result || table->uses[slot] != 0)
            return;
        anvil_value_t *base = gep->num_operands ? gep->operands[0] : NULL;
        anvil_opt_erase_instr(gep);
        table->uses[slot] = SIZE_MAX;
        anvil_instr_t *source = base && base->kind == ANVIL_VAL_INSTR ? base->data.instr : NULL;
        if (!source || !is_address(source))
            return;
        size_t base_slot = gep_slot(table, source->result);
        if (table->keys[base_slot] != source->result || table->uses[base_slot] == SIZE_MAX)
            return;
        table->uses[base_slot]--;
        gep = source;
    }
}

static bool sink_addresses(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->parent ? func->parent->ctx : NULL;
    size_t geps = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            geps += is_address(instr);
    if (!ctx || !geps)
        return true;

    gep_table_t table = {NULL, NULL, 16};
    while (table.capacity < 2 * geps)
        table.capacity *= 2;
    table.keys = calloc(table.capacity, sizeof(*table.keys));
    table.uses = calloc(table.capacity, sizeof(*table.uses));
    sink_use_t *moves = NULL;
    size_t num_moves = 0, cap_moves = 0;
    bool ok = table.keys && table.uses;
    for (anvil_block_t *block = func->blocks; ok && block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (is_address(instr))
                table.keys[gep_slot(&table, instr->result)] = instr->result;

    /* Every reference to a GEP, and the accesses in other blocks. */
    for (anvil_block_t *block = func->blocks; ok && block; block = block->next) {
        for (anvil_instr_t *user = block->first; ok && user; user = user->next) {
            for (size_t operand = 0; operand < user->num_operands; operand++) {
                anvil_value_t *value = user->operands[operand];
                if (!value || value->kind != ANVIL_VAL_INSTR || table.keys[gep_slot(&table, value)] != value)
                    continue;
                table.uses[gep_slot(&table, value)]++;
                anvil_instr_t *gep = value->data.instr;
                if (user->op == ANVIL_OP_PHI || gep->parent == block || !accesses_through(user, operand))
                    continue;
                if (num_moves == cap_moves) {
                    size_t grown_cap = cap_moves ? cap_moves * 2 : 16;
                    sink_use_t *grown = realloc(moves, grown_cap * sizeof(*grown));
                    ok = grown != NULL;
                    if (!ok)
                        break;
                    moves = grown;
                    cap_moves = grown_cap;
                }
                moves[num_moves++] = (sink_use_t){gep, user, operand};
            }
        }
    }

    /* One copy per GEP and block, ahead of the block's first such access. */
    bool *done = ok && num_moves ? calloc(num_moves, sizeof(*done)) : NULL;
    ok = ok && (!num_moves || done);
    for (size_t m = 0; ok && m < num_moves; m++) {
        if (done[m])
            continue;
        anvil_instr_t *gep = moves[m].gep;
        anvil_block_t *block = moves[m].user->parent;
        anvil_instr_t *first = NULL;
        for (anvil_instr_t *instr = block->first; instr && !first; instr = instr->next)
            for (size_t k = m; k < num_moves && !first; k++)
                if (!done[k] && moves[k].gep == gep && moves[k].user == instr)
                    first = instr;
        anvil_instr_t *copy = first ? copy_address(ctx, &table, gep, block, first, 0) : NULL;
        ok = copy != NULL;
        if (!ok)
            break;
        for (size_t k = m; k < num_moves; k++) {
            if (done[k] || moves[k].gep != gep || moves[k].user->parent != block)
                continue;
            moves[k].user->operands[moves[k].operand] = copy->result;
            table.uses[gep_slot(&table, gep->result)]--;
            done[k] = true;
        }
    }

    /* A GEP all of whose accesses moved goes, and a base GEP only it read. */
    for (size_t m = 0; ok && m < num_moves; m++)
        erase_unread(&table, moves[m].gep);

    free(done);
    free(moves);
    free(table.keys);
    free(table.uses);
    return ok;
}

/* A narrow signed load is extended by its sign, which costs an instruction
 * where the target's loads only zero-extend (a PowerPC byte) or have no
 * update form (PowerPC's lwa).  When every reader sees only its low bits,
 * the zero-extended value serves as well: compares at the value's width
 * (the printers compare narrow values with instructions of that width),
 * zero extension, truncation, and the stored value of a store. */
static bool reads_low_bits(const anvil_instr_t *user, size_t operand)
{
    switch (user->op) {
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
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_TRUNC:
        return true;
    case ANVIL_OP_STORE:
        return operand == 0;
    default:
        return false;
    }
}

/* Integer operations of one width whose result's low bits depend only on
 * their operands' low bits pass the question on to their own readers: a
 * same-width bitcast (a signedness change), add, subtract, multiply,
 * bitwise operations, shifts left, negation. */
static bool sign_relay(const anvil_instr_t *instr)
{
    if (!instr->result || !anvil_type_is_integer(instr->result->type) || !instr->num_operands)
        return false;
    unsigned width = anvil_type_bit_width(instr->result->type);
    if (instr->op != ANVIL_OP_BITCAST && !anvil_opt_low_bits_from_low(instr->op))
        return false;
    for (size_t o = 0; o < instr->num_operands; o++)
        if (!anvil_type_is_integer(instr->operands[o]->type) || (o == 0 || instr->op != ANVIL_OP_SHL ? anvil_type_bit_width(instr->operands[o]->type) != width : false))
            return false;
    return true;
}

static bool shifted_field(const anvil_value_t *value)
{
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (instr && instr->op == ANVIL_OP_AND && instr->num_operands == 2 && anvil_opt_is_const_int(instr->operands[1]))
        instr = instr->operands[0]->kind == ANVIL_VAL_INSTR ? instr->operands[0]->data.instr : NULL;
    return instr && (instr->op == ANVIL_OP_SHL || instr->op == ANVIL_OP_SHR) && instr->num_operands == 2 && anvil_opt_is_const_int(instr->operands[1]);
}

static void order_inserts(anvil_func_t *func)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_OR || instr->num_operands != 2 || !anvil_type_is_integer(instr->result->type) ||
                !shifted_field(instr->operands[0]) || shifted_field(instr->operands[1]))
                continue;
            anvil_value_t *field = instr->operands[0];
            instr->operands[0] = instr->operands[1];
            instr->operands[1] = field;
        }
    }
}

static void mark_sign_unobserved(anvil_func_t *func)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            anvil_type_t *type = instr->result ? instr->result->type : NULL;
            instr->sign_unobserved = (instr->op == ANVIL_OP_LOAD && type && anvil_type_is_integer(type) && type->kind != ANVIL_TYPE_I1 &&
                                      type->is_signed && anvil_type_bit_width(type) < 64) ||
                                     sign_relay(instr);
        }
    }
    /* Clear what some reader observes, through relays, to a fixed point. */
    for (bool changed = true; changed;) {
        changed = false;
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
                for (size_t o = 0; o < instr->num_operands; o++) {
                    anvil_value_t *operand = instr->operands[o];
                    if (operand && operand->kind == ANVIL_VAL_INSTR && operand->data.instr && operand->data.instr->sign_unobserved &&
                        !reads_low_bits(instr, o) && !(sign_relay(instr) && instr->sign_unobserved)) {
                        operand->data.instr->sign_unobserved = false;
                        changed = true;
                    }
                }
            }
        }
    }
    /* The flag is the loads' alone. */
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->op != ANVIL_OP_LOAD)
                instr->sign_unobserved = false;
}

/* An internal function called only directly is the module's own business:
 * where the target offers a cheaper convention for such functions
 * (anvil_ctx_local_call_convention: i386 passes the first integer
 * arguments in registers), its type and every call take it. */
static bool use_local_conventions(anvil_module_t *mod)
{
    anvil_ctx_t *ctx = mod->ctx;
    anvil_cc_t local = anvil_ctx_local_call_convention(ctx);
    if (local == ANVIL_CC_DEFAULT)
        return true;
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        anvil_type_t *type = func->type;
        if (func->is_declaration || func->linkage != ANVIL_LINK_INTERNAL || !type || type->kind != ANVIL_TYPE_FUNC || type->data.func.variadic ||
            !func->value)
            continue;
        anvil_cc_t current = type->data.func.cc, resolved;
        if (!anvil_cc_resolve(ctx, ANVIL_CC_DEFAULT, &resolved) || current != resolved || current == local)
            continue;
        bool plain = true;
        for (size_t p = 0; p < type->data.func.num_params && plain; p++)
            plain = anvil_type_func_param_attr(type, p) == ANVIL_PARAM_PLAIN;
        if (!plain || !anvil_opt_direct_calls(mod, func, &current, NULL))
            continue;
        anvil_type_t *changed = anvil_type_func_cc(ctx, type->data.func.ret, type->data.func.params, type->data.func.num_params, false, local);
        anvil_type_t *pointer = changed ? anvil_type_ptr(ctx, changed) : NULL;
        if (!pointer)
            return false;
        func->type = changed;
        func->value->type = pointer;
        for (anvil_func_t *caller = mod->funcs; caller; caller = caller->next)
            for (anvil_block_t *block = caller->blocks; block; block = block->next)
                for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                    if (instr->op == ANVIL_OP_CALL && instr->num_operands && instr->operands[0] == func->value)
                        instr->call_cc = local;
    }
    return true;
}

/* Internal functions nothing alive refers to (inlined everywhere, or never
 * called) go: the live ones are those the module exports, those an
 * initializer names, and those a live function's instructions name. */
static bool remove_dead_functions(anvil_module_t *mod)
{
    size_t count = 0;
    for (anvil_func_t *func = mod->funcs; func; func = func->next)
        count++;
    if (!count)
        return true;
    anvil_func_t **funcs = malloc(count * sizeof(*funcs));
    bool *live = calloc(count, sizeof(*live));
    size_t *work = malloc(count * sizeof(*work));
    if (!funcs || !live || !work) {
        free(funcs);
        free(live);
        free(work);
        return false;
    }
    size_t at = 0, pending = 0;
    for (anvil_func_t *func = mod->funcs; func; func = func->next)
        funcs[at++] = func;
    for (size_t f = 0; f < count; f++) {
        bool root = funcs[f]->linkage != ANVIL_LINK_INTERNAL || funcs[f]->is_declaration || !funcs[f]->value;
        for (const anvil_global_t *global = mod->globals; !root && global; global = global->next)
            root = global->value && anvil_opt_initializer_names(global->value->data.global.init, funcs[f]->value);
        if (root) {
            live[f] = true;
            work[pending++] = f;
        }
    }
    while (pending) {
        anvil_func_t *func = funcs[work[--pending]];
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                for (size_t o = 0; o < instr->num_operands; o++) {
                    const anvil_value_t *operand = instr->operands[o];
                    if (operand->kind == ANVIL_VAL_CONST_SYMBOL_ADDR || operand->kind == ANVIL_VAL_CONST_GEP)
                        operand = operand->data.reloc.symbol;
                    if (!operand || operand->kind != ANVIL_VAL_FUNC)
                        continue;
                    for (size_t f = 0; f < count; f++)
                        if (!live[f] && funcs[f]->value == operand) {
                            live[f] = true;
                            work[pending++] = f;
                        }
                }
    }
    for (size_t f = 0; f < count; f++)
        if (!live[f])
            anvil_module_unlink_func(mod, funcs[f]);
    free(funcs);
    free(live);
    free(work);
    return true;
}

/* The value block `target` (PHIs, then a return) returns when entered from
 * `from` after `call`: the call's result, directly or through a PHI, or
 * nothing.  False when it is something else, or the block more than that. */
static bool returns_call(const anvil_block_t *target, const anvil_block_t *from, const anvil_instr_t *call, anvil_value_t **value,
                         const anvil_instr_t **returned)
{
    const anvil_instr_t *ret = target->first;
    while (ret && (ret->op == ANVIL_OP_PHI || ret->op == ANVIL_OP_NOP))
        ret = ret->next;
    if (!ret || ret->op != ANVIL_OP_RET)
        return false;
    *returned = ret;
    *value = ret->num_operands ? ret->operands[0] : NULL;
    const anvil_instr_t *phi = *value && (*value)->kind == ANVIL_VAL_INSTR ? (*value)->data.instr : NULL;
    if (phi && phi->op == ANVIL_OP_PHI && phi->parent == target) {
        for (size_t i = 0; i < phi->num_phi_incoming; i++)
            if (phi->phi_blocks[i] == from)
                *value = phi->operands[i];
    }
    return !*value || *value == call->result;
}

/* A block ending in a call and a branch to a block that only returns (the
 * merge of `return c ? f(x) : g(x)`) returns itself, so that the call can
 * be a sibling call (anvil_func_makes_sibling_calls); the merge block goes
 * once nothing branches to it. */
static bool return_after_calls(anvil_func_t *func)
{
    if (!anvil_func_makes_sibling_calls(func))
        return true;
    anvil_ctx_t *ctx = func->owner_ctx;
    bool changed = false;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *branch = block->last, *call = branch ? branch->prev : NULL;
        while (call && call->op == ANVIL_OP_NOP)
            call = call->prev;
        anvil_block_t *target = branch && branch->op == ANVIL_OP_BR ? branch->true_block : NULL;
        anvil_value_t *value;
        const anvil_instr_t *original;
        if (!target || target == block || !anvil_call_args_plain(call) || !returns_call(target, block, call, &value, &original))
            continue;
        anvil_instr_t *ret = anvil_instr_create(ctx, ANVIL_OP_RET, ctx->type_void, NULL);
        if (!ret || (value && !anvil_instr_add_operand(ret, value))) {
            if (ret)
                anvil_instr_discard_new(ctx, ret);
            if (changed)
                anvil_func_invalidate_cfg(func);
            return false;
        }
        ret->loc = original->loc;
        anvil_opt_insert_before(branch, ret);
        anvil_opt_erase_instr(branch);
        for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
            anvil_opt_phi_remove_incoming(phi, block);
        if (!anvil_opt_entered_from_other(func, target, NULL))
            anvil_func_unlink_block(func, target);
        changed = true;
    }
    if (changed)
        anvil_func_invalidate_cfg(func);
    return true;
}

/* The one instruction reading `value` once, or NULL. */
static anvil_instr_t *sole_reader(const anvil_func_t *func, const anvil_value_t *value)
{
    anvil_instr_t *reader = NULL;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands; operand++)
                if (instr->operands[operand] == value) {
                    if (reader)
                        return NULL;
                    reader = instr;
                }
    return reader;
}

/* x * (2^k - 1), k >= 3, becomes (x << k) - x where the CPU runs a shift
 * and a subtract sooner than a multiply (anvil_ctx_shift_subtract_multiplies),
 * for values in one register.  A product read only by an add of c in its
 * own block (not a loop the product was hoisted out of) becomes (c - x) +
 * (x << k), unless c is a constant (which the add takes in place) or a PHI
 * (a recurrence through c would take one step more): x reaches the sum in
 * two steps instead of three (a hash's h * 31 + byte), and a target with
 * shifted operands adds the shift in place.  False only on allocation
 * failure, the rewrites made before it kept. */
static bool decompose_multiplies(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->parent ? func->parent->ctx : NULL;
    const anvil_arch_info_t *arch = ctx ? anvil_ctx_get_arch_info(ctx) : NULL;
    if (!arch || !anvil_ctx_shift_subtract_multiplies(ctx))
        return true;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first, *next; instr; instr = next) {
            next = instr->next;
            anvil_type_t *type = instr->result ? instr->result->type : NULL;
            if (instr->op != ANVIL_OP_MUL || instr->num_operands != 2 || !type || !anvil_type_is_integer(type) || type->size < 4 ||
                anvil_opt_wider_than_word(ctx, type) || instr->operands[1]->kind != ANVIL_VAL_CONST_INT)
                continue;
            unsigned bits = (unsigned)type->size * 8;
            uint64_t mask = anvil_opt_width_mask(bits);
            uint64_t factor = (uint64_t)instr->operands[1]->data.i & mask;
            int shift = 0;
            if (factor < 7 || factor == mask || !anvil_opt_power_of_two_bits(factor + 1, &shift))
                continue;
            anvil_value_t *x = instr->operands[0];
            anvil_instr_t *reader = sole_reader(func, instr->result);
            size_t side = reader && reader->num_operands == 2 && reader->operands[1] == instr->result;
            bool beside = reader && reader->op == ANVIL_OP_ADD && reader->num_operands == 2 && reader->parent == instr->parent;
            anvil_value_t *addend = beside ? reader->operands[1 - side] : NULL;
            if (addend && (addend->kind == ANVIL_VAL_CONST_INT || (addend->kind == ANVIL_VAL_INSTR && addend->data.instr->op == ANVIL_OP_PHI)))
                addend = NULL;
            anvil_instr_t *shifted = anvil_opt_make_binary(ctx, ANVIL_OP_SHL, type, x, anvil_opt_make_const_int(ctx, type, shift), "shifted");
            anvil_instr_t *difference = shifted ? anvil_opt_make_binary(ctx, ANVIL_OP_SUB, type, addend ? addend : shifted->result, x, "less") : NULL;
            if (!difference)
                return false;
            if (addend) {
                anvil_opt_insert_before(reader, difference);
                anvil_opt_insert_before(reader, shifted);
                reader->operands[0] = difference->result;
                reader->operands[1] = shifted->result;
                reader->no_wrap = false;
            } else {
                anvil_opt_insert_before(instr, shifted);
                anvil_opt_insert_before(instr, difference);
                anvil_opt_replace_uses_in_func(func, instr->result, difference->result);
            }
            anvil_opt_erase_instr(instr);
        }
    }
    return true;
}

/* The select of two integer constants in `instr`'s block (not one hoisted
 * out of its loop) that operand `side` of add or subtract `instr` reads
 * (the subtract reading it second), directly or
 * through a bitcast between integers of one size, when nothing else reads
 * the select or the bitcast (*cast: the bitcast, or NULL); NULL otherwise. */
static anvil_instr_t *constant_select_operand(const anvil_func_t *func, const anvil_instr_t *instr, size_t side, anvil_instr_t **cast)
{
    const anvil_value_t *operand = instr->operands[side];
    anvil_instr_t *select = operand->kind == ANVIL_VAL_INSTR ? operand->data.instr : NULL;
    *cast = NULL;
    if (select && select->op == ANVIL_OP_BITCAST && select->num_operands == 1 && select->operands[0]->kind == ANVIL_VAL_INSTR &&
        anvil_type_is_integer(select->operands[0]->type) && select->operands[0]->type->size == operand->type->size) {
        if (anvil_opt_count_readers(func, select->result, 2) != 1)
            return NULL;
        *cast = select;
        select = select->operands[0]->data.instr;
    }
    if (!select || select->op != ANVIL_OP_SELECT || select->num_operands != 3 || (instr->op == ANVIL_OP_SUB && side == 0) || select->parent != instr->parent ||
        select->operands[1]->kind != ANVIL_VAL_CONST_INT || select->operands[2]->kind != ANVIL_VAL_CONST_INT)
        return NULL;
    return anvil_opt_count_readers(func, select->result, 2) == 1 ? select : NULL;
}

/* x + (c ? k1 : k2) becomes c ? x + k1 : x + k2, and x - (c ? k1 : k2)
 * c ? x + -k1 : x + -k2, where the CPU's selects and adds make it no
 * dearer (anvil_ctx_select_spreads_constant_adds), for values in one
 * register; an arm of 0 is x itself.  False only on allocation failure, the
 * rewrites made before it kept. */
static bool spread_constant_adds(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->parent ? func->parent->ctx : NULL;
    const anvil_arch_info_t *arch = ctx ? anvil_ctx_get_arch_info(ctx) : NULL;
    if (!arch || !anvil_ctx_select_spreads_constant_adds(ctx))
        return true;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first, *next; instr; instr = next) {
            next = instr->next;
            anvil_type_t *type = instr->result ? instr->result->type : NULL;
            if ((instr->op != ANVIL_OP_ADD && instr->op != ANVIL_OP_SUB) || instr->num_operands != 2 || !type || !anvil_type_is_integer(type) ||
                anvil_opt_wider_than_word(ctx, type))
                continue;
            anvil_instr_t *cast;
            size_t side = constant_select_operand(func, instr, 0, &cast) ? 0 : 1;
            anvil_instr_t *select = constant_select_operand(func, instr, side, &cast);
            if (!select)
                continue;
            anvil_value_t *other = instr->operands[1 - side];
            int64_t sign = instr->op == ANVIL_OP_SUB ? -1 : 1;
            anvil_value_t *then_constant = anvil_opt_make_const_int(ctx, type, (int64_t)((uint64_t)sign * (uint64_t)select->operands[1]->data.i));
            anvil_value_t *else_constant = anvil_opt_make_const_int(ctx, type, (int64_t)((uint64_t)sign * (uint64_t)select->operands[2]->data.i));
            anvil_instr_t *then_add = anvil_opt_is_zero(then_constant) ? NULL : anvil_opt_make_binary(ctx, ANVIL_OP_ADD, type, other, then_constant, "spread");
            anvil_instr_t *else_add = anvil_opt_is_zero(else_constant) ? NULL : anvil_opt_make_binary(ctx, ANVIL_OP_ADD, type, other, else_constant, "spread");
            bool made = (then_add || anvil_opt_is_zero(then_constant)) && (else_add || anvil_opt_is_zero(else_constant));
            anvil_instr_t *spread = made ? anvil_opt_make_instr(ctx, ANVIL_OP_SELECT, type, select->operands[0], then_add ? then_add->result : other, "spread")
                                         : NULL;
            if (!spread || !anvil_instr_add_operand(spread, else_add ? else_add->result : other))
                return false;
            if (then_add)
                anvil_opt_insert_before(instr, then_add);
            if (else_add)
                anvil_opt_insert_before(instr, else_add);
            anvil_opt_insert_before(instr, spread);
            anvil_opt_replace_uses_in_func(func, instr->result, spread->result);
            anvil_opt_erase_instr(instr);
            if (cast)
                anvil_opt_erase_instr(cast);
            anvil_opt_erase_instr(select);
        }
    }
    return true;
}

/* The compare an order of x >> k against a constant becomes: x against
 * `moved` in `op`, x as `compared`. */
typedef struct {
    anvil_op_t op;
    anvil_type_t *compared;
    uint64_t moved;
} unshifted_t;

/* The shift that `compare` orders against a constant c, when x itself may
 * be compared instead (*plan): x >> k < c is x < c << k and x >> k <= c is
 * x <= (c << k) + 2^k - 1 (> and >= alike), where the CPU's compare holds
 * the moved constant in the instruction (anvil_ctx_compare_immediate).  An
 * arithmetic shift in a signed order, a logical one in either (its result
 * is never negative, so a signed order of it is the unsigned order of x),
 * c among the shift's results, the shift read directly or through a
 * bitcast between integers of one size (*cast; C's (int)((unsigned)x >>
 * k)).  NULL otherwise. */
static anvil_instr_t *unshifted_compare(anvil_ctx_t *ctx, const anvil_instr_t *compare, anvil_instr_t **cast, unshifted_t *plan)
{
    if (!anvil_op_is_order_compare(compare->op) || compare->num_operands != 2 || compare->operands[0]->kind != ANVIL_VAL_INSTR ||
        compare->operands[1]->kind != ANVIL_VAL_CONST_INT)
        return NULL;
    anvil_instr_t *shift = compare->operands[0]->data.instr;
    anvil_type_t *type = compare->operands[0]->type;
    *cast = NULL;
    if (shift && shift->op == ANVIL_OP_BITCAST && shift->num_operands == 1 && shift->operands[0]->kind == ANVIL_VAL_INSTR &&
        anvil_type_is_integer(shift->operands[0]->type) && shift->operands[0]->type->size == type->size) {
        *cast = shift;
        shift = shift->operands[0]->data.instr;
    }
    if (!shift || (shift->op != ANVIL_OP_SHR && shift->op != ANVIL_OP_SAR) || shift->num_operands != 2 || shift->operands[1]->kind != ANVIL_VAL_CONST_INT ||
        !anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_I1)
        return NULL;
    unsigned bits = anvil_type_bit_width(type);
    uint64_t amount = anvil_const_int_unsigned_value(shift->operands[1]);
    bool logical = shift->op == ANVIL_OP_SHR, is_unsigned = anvil_op_is_unsigned_compare(compare->op);
    if (bits == 0 || bits > 64 || amount == 0 || amount >= bits || (is_unsigned && !logical))
        return NULL;
    uint64_t mask = anvil_opt_width_mask(bits), sign = anvil_opt_sign_bit(bits);
    uint64_t raw = anvil_const_int_unsigned_value(compare->operands[1]) & mask;
    /* The shift's results run from low to high; c is read in the
     * compare's order. */
    int64_t low = logical ? 0 : -(int64_t)(sign >> amount), high = (int64_t)((logical ? mask : mask >> 1) >> amount);
    int64_t c = is_unsigned ? (int64_t)raw : anvil_opt_sign_extend(raw, bits);
    if (is_unsigned ? raw > (uint64_t)high : c < low || c > high)
        return NULL;
    bool upper = compare->op == ANVIL_OP_CMP_LE || compare->op == ANVIL_OP_CMP_GT || compare->op == ANVIL_OP_CMP_ULE || compare->op == ANVIL_OP_CMP_UGT;
    plan->moved = ((uint64_t)c << amount) + (upper ? anvil_opt_width_mask((unsigned)amount) : 0);
    plan->op = logical ? anvil_op_unsigned_order(compare->op) : compare->op;
    plan->compared = logical ? anvil_type_int_of_width(ctx, bits, false) : type;
    if (!plan->compared || !anvil_ctx_compare_immediate(ctx, logical ? (int64_t)(plan->moved & mask) : (int64_t)plan->moved, bits, logical))
        return NULL;
    return shift;
}

/* Whether every reader of `value` is a compare unshifted_compare takes or,
 * `through_cast`, a bitcast between integers of one size read only so. */
static bool read_by_unshifted(const anvil_func_t *func, anvil_ctx_t *ctx, const anvil_value_t *value, bool through_cast)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                if (instr->operands[operand] != value)
                    continue;
                anvil_instr_t *cast;
                unshifted_t plan;
                bool relay = through_cast && instr->op == ANVIL_OP_BITCAST && instr->result && anvil_type_is_integer(instr->result->type) &&
                             instr->result->type->size == value->type->size;
                if (relay ? !read_by_unshifted(func, ctx, instr->result, false) : !unshifted_compare(ctx, instr, &cast, &plan))
                    return false;
            }
        }
    }
    return true;
}

/* An order of x >> k against a constant compares x against the constant
 * moved left (unshifted_compare) when every reader of the shift is such a
 * compare: the shift goes, and the compares no longer wait for it.  A
 * shift other readers keep would leave x live beside it, a register more
 * for no gain.  False only on allocation failure, the rewrites made before
 * it kept. */
static bool compare_unshifted(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->parent ? func->parent->ctx : NULL;
    for (anvil_block_t *block = func->blocks; ctx && block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            anvil_instr_t *between;
            unshifted_t plan;
            anvil_instr_t *shift = unshifted_compare(ctx, instr, &between, &plan);
            if (!shift || !read_by_unshifted(func, ctx, shift->result, true))
                continue;
            anvil_value_t *x = shift->operands[0];
            anvil_instr_t *cast = anvil_types_equal(plan.compared, x->type) ? NULL : anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, plan.compared, x, NULL, "unshifted");
            anvil_value_t *bound = anvil_opt_make_const_int(ctx, plan.compared, (int64_t)plan.moved);
            if (!bound || (!cast && !anvil_types_equal(plan.compared, x->type)))
                return false;
            if (cast)
                anvil_opt_insert_before(instr, cast);
            instr->op = plan.op;
            instr->operands[0] = cast ? cast->result : x;
            instr->operands[1] = bound;
            if (between && anvil_opt_count_readers(func, between->result, 1) == 0)
                anvil_opt_erase_instr(between);
            if (anvil_opt_count_readers(func, shift->result, 1) == 0)
                anvil_opt_erase_instr(shift);
        }
    }
    return true;
}

/* The x of `test` when it is x < 0 or 0 > x on a scalar integer x (a
 * signed order), else NULL. */
static anvil_value_t *sign_tested(const anvil_value_t *test)
{
    const anvil_instr_t *compare = test->kind == ANVIL_VAL_INSTR ? test->data.instr : NULL;
    if (!compare || compare->num_operands != 2)
        return NULL;
    anvil_value_t *x = compare->op == ANVIL_OP_CMP_LT && anvil_opt_is_zero(compare->operands[1])   ? compare->operands[0]
                     : compare->op == ANVIL_OP_CMP_GT && anvil_opt_is_zero(compare->operands[0]) ? compare->operands[1]
                                                                                                    : NULL;
    return x && anvil_type_is_integer(x->type) && x->type->kind != ANVIL_TYPE_I1 ? x : NULL;
}

/* An extension of x < 0 to an integer is x's sign bit shifted down: x >>
 * (w - 1), logical for a zero extension and arithmetic for a sign
 * extension, then extended, truncated or reinterpreted to the result's
 * width (no compare and no flag moved into a register).  Scalars only, and
 * after the vectorizer, which reads the extension as a select of the
 * compare; the compare goes when nothing else reads it.  False only on
 * allocation failure, each rewrite made before it complete. */
static bool shift_sign_tests(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->parent ? func->parent->ctx : NULL;
    for (anvil_block_t *block = func->blocks; ctx && block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if ((instr->op != ANVIL_OP_ZEXT && instr->op != ANVIL_OP_SEXT) || instr->num_operands != 1 || !instr->result ||
                !anvil_type_is_integer(instr->result->type) || !instr->operands[0]->type || instr->operands[0]->type->kind != ANVIL_TYPE_I1)
                continue;
            anvil_value_t *x = sign_tested(instr->operands[0]);
            if (!x)
                continue;
            unsigned width = anvil_type_bit_width(x->type), bits = anvil_type_bit_width(instr->result->type);
            anvil_value_t *count = anvil_opt_make_const_int(ctx, x->type, (int64_t)width - 1);
            anvil_instr_t *shift = count ? anvil_opt_make_instr(ctx, instr->op == ANVIL_OP_SEXT ? ANVIL_OP_SAR : ANVIL_OP_SHR, x->type, x, count, "sign.bit")
                                         : NULL;
            if (!shift)
                return false;
            anvil_value_t *test = instr->operands[0];
            anvil_opt_insert_before(instr, shift);
            if (bits < width)
                instr->op = ANVIL_OP_TRUNC;
            else if (bits == width)
                instr->op = ANVIL_OP_BITCAST;
            instr->operands[0] = shift->result;
            if (anvil_opt_count_readers(func, test, 1) == 0)
                anvil_opt_erase_instr(test->data.instr);
        }
    }
    return true;
}

/* Whether every reader of `count` (a count of `operand`, or a bitcast of
 * one) is a select that takes it only where its condition proves
 * `operand` nonzero (x ? ctz(x) : k), or such a bitcast. */
static bool read_only_when_nonzero(const anvil_value_facts_t *facts, const anvil_def_use_t *uses, const anvil_value_t *count, const anvil_value_t *operand)
{
    size_t index = anvil_def_use_definition(uses, count);
    if (index == SIZE_MAX || uses->use_offsets[index] == uses->use_offsets[index + 1])
        return false;
    for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++) {
        const anvil_instr_t *reader = uses->instructions[uses->users[use]];
        if (reader->op == ANVIL_OP_BITCAST && reader->result && read_only_when_nonzero(facts, uses, reader->result, operand))
            continue;
        if (reader->op != ANVIL_OP_SELECT || reader->num_operands != 3 || reader->operands[0] == count ||
            (reader->operands[1] == count) == (reader->operands[2] == count))
            return false;
        anvil_int_facts_t taken = anvil_opt_facts_refine(facts, anvil_opt_facts_at(facts, operand, reader->parent), operand, reader->operands[0],
                                                         reader->operands[1] == count);
        if (!taken.umin)
            return false;
    }
    return true;
}

/* Whether the operand of count `instr` is never zero where its count is
 * read: its facts where the count runs exclude zero (a known one bit, a
 * dominating test, a phi of values each nonzero on its edge), or selects
 * read the count only for a nonzero operand. */
static bool count_operand_nonzero(const anvil_value_facts_t *facts, const anvil_def_use_t *uses, const anvil_instr_t *instr)
{
    const anvil_value_t *value = instr->operands[0];
    return anvil_opt_facts_at(facts, value, instr->parent).umin != 0 || read_only_when_nonzero(facts, uses, instr->result, value);
}

static bool is_count(const anvil_instr_t *instr)
{
    return (instr->op == ANVIL_OP_CTLZ || instr->op == ANVIL_OP_CTTZ) && instr->num_operands == 1;
}

/* The width of the integer values whose halves are a target word each
 * (0: the target has no such values). */
static unsigned double_word_bits(const anvil_func_t *func)
{
    unsigned bits = 2 * anvil_opt_word_bits(func->owner_ctx);
    return bits <= 64 ? bits : 0;
}

static bool double_word(const anvil_instr_t *instr, unsigned bits)
{
    return bits && instr->result && instr->result->type && anvil_type_is_integer(instr->result->type) &&
           anvil_type_bit_width(instr->result->type) == bits;
}

/* The upper-half marks of a double-word result from its facts. */
static void mark_upper_half(const anvil_value_facts_t *facts, anvil_instr_t *instr, unsigned bits)
{
    anvil_int_facts_t known = anvil_opt_facts_of(facts, instr->result);
    unsigned half = bits / 2;
    int64_t lowest, highest;
    anvil_opt_int_limits(half, false, &lowest, &highest);
    instr->upper_half_zero = known.umin <= known.umax && known.umax <= anvil_opt_width_mask(half);
    instr->upper_half_sign = known.umin <= known.umax && known.smin >= lowest && known.smax <= highest;
}

/* A sign extension of a value known non-negative where it runs, which
 * a zero extension computes as well; no target makes that one dearer. */
static bool extends_nonnegative(const anvil_value_facts_t *facts, const anvil_instr_t *instr)
{
    const anvil_value_t *source = instr->num_operands == 1 ? instr->operands[0] : NULL;
    return instr->op == ANVIL_OP_SEXT && source && anvil_type_is_integer(source->type) && source->type->kind != ANVIL_TYPE_I1 &&
           anvil_opt_facts_at(facts, source, instr->parent).smin >= 0;
}

/* The rewrite and the marks read from value facts: sign extensions of
 * non-negative values become zero extensions (here, after the loop passes,
 * which read an extension matching its source's signedness), counts whose
 * operand is never zero where they are read are marked, and so are the
 * upper halves of double-word results. */
static bool mark_value_facts(anvil_func_t *func)
{
    bool any = false;
    unsigned bits = double_word_bits(func);
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            instr->operand_nonzero = false;
            instr->upper_half_zero = false;
            instr->upper_half_sign = false;
            any |= is_count(instr) || double_word(instr, bits) || instr->op == ANVIL_OP_SEXT;
        }
    }
    if (!any)
        return true;
    anvil_def_use_t uses;
    if (!anvil_def_use_build(func, &uses))
        return false;
    anvil_opt_cfg_t cfg;
    bool built = anvil_opt_cfg_build(func, &cfg);
    anvil_value_facts_t *facts = built ? anvil_opt_value_facts(func, &uses, &cfg) : NULL;
    bool solved = facts != NULL;
    for (anvil_block_t *block = func->blocks; facts && block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            instr->operand_nonzero = is_count(instr) && count_operand_nonzero(facts, &uses, instr);
            if (extends_nonnegative(facts, instr))
                instr->op = ANVIL_OP_ZEXT;
            if (double_word(instr, bits))
                mark_upper_half(facts, instr, bits);
        }
    anvil_opt_value_facts_destroy(facts);
    if (built)
        anvil_opt_cfg_destroy(&cfg);
    anvil_def_use_destroy(&uses);
    return solved;
}

/* By-value aggregates moved in registers (aggregate_registers.c): the
 * function's own objects split and promoted, the parts' assembly folded. */
static bool registers_for_aggregates(anvil_func_t *func)
{
    anvil_pass_manager_t *pm = anvil_ctx_get_pass_manager(func->parent->ctx);
    bool changed = false;
    if (!anvil_pass_manager_is_enabled(pm, ANVIL_PASS_SROA) || !anvil_pass_manager_is_enabled(pm, ANVIL_PASS_MEM2REG))
        return true;
    if (!anvil_opt_aggregate_registers(func, &changed))
        return false;
    const struct {
        anvil_pass_id_t id;
        anvil_pass_result_t (*run)(anvil_func_t *);
    } cleanup[] = {
        {ANVIL_PASS_SROA, anvil_pass_sroa},
        {ANVIL_PASS_MEM2REG, anvil_pass_mem2reg},
        {ANVIL_PASS_CONST_FOLD, anvil_pass_const_fold},
        {ANVIL_PASS_COPY_PROP, anvil_pass_copy_prop},
        {ANVIL_PASS_DCE, anvil_pass_dce},
    };
    for (size_t index = 0; changed && index < sizeof(cleanup) / sizeof(cleanup[0]); index++)
        if (anvil_pass_manager_is_enabled(pm, cleanup[index].id) && cleanup[index].run(func) == ANVIL_PASS_RUN_ERROR)
            return false;
    return true;
}

/* A bitcast between an integer and a floating value of one size. */
static bool crosses_register_files(const anvil_value_t *value)
{
    const anvil_instr_t *cast = value && value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!cast || cast->op != ANVIL_OP_BITCAST || cast->num_operands != 1 || !cast->result)
        return false;
    anvil_type_t *from = cast->operands[0]->type, *to = cast->result->type;
    bool integers = anvil_type_is_integer(from) && from->kind != ANVIL_TYPE_I1 && anvil_type_is_floating(to);
    return (integers || (anvil_type_is_floating(from) && anvil_type_is_integer(to) && to->kind != ANVIL_TYPE_I1)) && from->size == to->size;
}

/* The load a bitcast between an integer and a floating type alone reads
 * (`load`), or the store of such a bitcast (`instr` itself): through an
 * address of pointer type, neither volatile. */
static anvil_instr_t *unconverted_access(anvil_instr_t *instr, bool loads, const anvil_def_use_t *uses)
{
    if (loads) {
        anvil_instr_t *load = instr->op == ANVIL_OP_BITCAST && crosses_register_files(instr->result) && instr->operands[0]->kind == ANVIL_VAL_INSTR
                                  ? instr->operands[0]->data.instr
                                  : NULL;
        if (!load || load->op != ANVIL_OP_LOAD || load->num_operands != 1 || anvil_def_use_count(uses, load->result) != 1)
            return NULL;
        return !load->memory_access.is_volatile && load->operands[0]->type->kind == ANVIL_TYPE_PTR ? load : NULL;
    }
    bool store = instr->op == ANVIL_OP_STORE && instr->num_operands == 2 && !instr->memory_access.is_volatile && crosses_register_files(instr->operands[0]);
    return store && instr->operands[1]->type->kind == ANVIL_TYPE_PTR ? instr : NULL;
}

/* A load only a bitcast between an integer and a floating type reads loads
 * the bitcast's type, and then a store of such a bitcast stores its operand,
 * through the address cast to point to it: the same bytes move without a
 * transfer between register files, nor a split into words of a value wider
 * than the general registers (the copy of a struct in words, its fields
 * floating), where floating loads and stores keep every bit pattern (the
 * architecture's exact_float_features).  The loads go first: each one's
 * single use is counted before a store rewrite adds a use of a load. */
static bool access_unconverted(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->parent->ctx;
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    /* A floating access of bits only a transfer between register files
     * keeps exactly would lose them where floating loads need not. */
    if (!arch || !anvil_ctx_has_feature(ctx, arch->exact_float_features))
        return true;
    anvil_def_use_t uses;
    if (!anvil_def_use_build(func, &uses))
        return false;
    bool ok = true;
    bool stored = false;
    for (int loads = 1; ok && loads >= 0; loads--)
        for (anvil_block_t *block = func->blocks; ok && block; block = block->next)
            for (anvil_instr_t *instr = block->first, *next; ok && instr; instr = next) {
                next = instr->next;
                anvil_instr_t *access = unconverted_access(instr, loads, &uses);
                if (!access)
                    continue;
                anvil_type_t *type = loads ? instr->result->type : instr->operands[0]->data.instr->operands[0]->type;
                anvil_type_t *pointer = anvil_type_ptr(ctx, type);
                anvil_value_t *address = access->operands[loads ? 0 : 1];
                anvil_instr_t *cast = pointer ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, pointer, address, NULL, "unconverted.address") : NULL;
                anvil_instr_t *read = cast && loads ? anvil_opt_make_instr(ctx, ANVIL_OP_LOAD, type, cast->result, NULL, "unconverted") : NULL;
                ok = cast && (!loads || (read && anvil_instr_copy_attributes(read, access)));
                if (!ok)
                    break;
                anvil_opt_insert_before(access, cast);
                if (!loads) {
                    instr->operands[0] = instr->operands[0]->data.instr->operands[0];
                    instr->operands[1] = cast->result;
                    stored = true;
                    continue;
                }
                anvil_opt_insert_before(access, read);
                anvil_opt_replace_uses_in_func(func, instr->result, read->result);
                anvil_opt_erase_instr(instr);
                anvil_opt_erase_instr(access);
            }
    anvil_def_use_destroy(&uses);
    /* A bitcast only stores read is left without a use. */
    return ok && (!stored || anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR);
}

bool anvil_opt_prepare_codegen(anvil_module_t *mod)
{
    if (!mod)
        return false;
    if (!remove_dead_functions(mod))
        return false;
    if (!use_local_conventions(mod))
        return false;
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        if (func->is_declaration)
            continue;
        if (!registers_for_aggregates(func) || !access_unconverted(func))
            return false;
        anvil_pass_result_t streams = anvil_opt_loop_strength_late(func);
        if (streams == ANVIL_PASS_RUN_ERROR)
            return false;
        /* A stream's start in an inner loop's preheader may depend on an
         * outer loop's index through an invariant step, which LICM moves
         * out of the outer loop (its reassociation of GEPs); the addresses
         * it leaves unread go. */
        if (streams == ANVIL_PASS_RUN_CHANGED && anvil_pass_manager_is_enabled(anvil_ctx_get_pass_manager(mod->ctx), ANVIL_PASS_LICM)) {
            anvil_pass_result_t hoisted = anvil_pass_licm(func);
            if (hoisted == ANVIL_PASS_RUN_ERROR || (hoisted == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(func) == ANVIL_PASS_RUN_ERROR))
                return false;
        }
        if (!sink_addresses(func) || !decompose_multiplies(func) || !spread_constant_adds(func) || !compare_unshifted(func) || !shift_sign_tests(func) ||
            !return_after_calls(func))
            return false;
        order_inserts(func);
        if (!mark_value_facts(func))
            return false;
        mark_sign_unobserved(func);
    }
    return true;
}
