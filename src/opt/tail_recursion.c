/*
 * ANVIL - Tail-recursion elimination (ANVIL_PASS_TAIL_RECURSION)
 *
 * A function that returns f(args) of itself, or x op f(args) (op one of the
 * integer operations that are associative and commutative modulo 2^n: ADD,
 * MUL, AND, OR, XOR, all wrapping, and x a value computed before the call),
 * with nothing after the call but that operation, needs no new frame for
 * the call: the old entry becomes a loop header whose PHIs take each
 * parameter (the arguments on the back edge) and an accumulator of the x's
 * from op's identity, every such return becomes a jump back, and every
 * other return combines the accumulator with its value.  One accumulator
 * serves one operation: returns combining by another stay calls.
 *
 *     fib(n) = n < 2 ? n : fib(n - 1) + fib(n - 2)
 *  becomes  acc = 0; while (n >= 2) { acc += fib(n - 1); n -= 2; } return acc + n
 *     fact(n) = n <= 1 ? 1 : n * fact(n - 1)
 *  becomes  acc = 1; while (n > 1) { acc *= n; n -= 1; } return acc * 1
 *
 * A function whose frame a call may still need (anvil_func_frame_reusable:
 * allocas the recursion would share, variadic or by-value arguments, tail
 * calls disabled) is left alone.
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>

enum { TR_SITE_LIMIT = 16 };

typedef struct {
    anvil_block_t *block;       /* holds the call; ends in the return or a jump to it */
    anvil_instr_t *call;
    anvil_instr_t *combine;     /* x op call, or NULL */
    anvil_value_t *operand;     /* x, or NULL */
    anvil_instr_t *phi;         /* the return's PHI taking the value from `block`, or NULL */
} tr_site_t;

/* The operations an accumulator may stand for: anvil_opt_integer_identity's,
 * associative and commutative as they wrap. */
static bool accumulates(anvil_op_t op)
{
    int64_t identity;
    return anvil_opt_integer_identity(op, &identity);
}

static bool self_call(const anvil_func_t *func, const anvil_instr_t *instr)
{
    return instr && instr->op == ANVIL_OP_CALL && instr->num_operands == func->num_params + 1 && instr->operands[0] == func->value &&
           !instr->call_arg_attrs;
}

static size_t use_count(const anvil_def_use_t *uses, const anvil_value_t *value)
{
    size_t definition = anvil_def_use_definition(uses, value);
    return definition == SIZE_MAX ? 0 : uses->use_offsets[definition + 1] - uses->use_offsets[definition];
}

/* Whether only `combine` (or nothing) and `block`'s terminator follow
 * `call`, and `operand` (when in `block`) comes before it. */
static bool tail_position(const anvil_block_t *block, const anvil_instr_t *call, const anvil_instr_t *combine, const anvil_value_t *operand)
{
    if (operand && operand->kind == ANVIL_VAL_INSTR && operand->data.instr->parent == block) {
        bool before = false;
        for (const anvil_instr_t *scan = block->first; scan && scan != call; scan = scan->next)
            before |= scan == operand->data.instr;
        if (!before)
            return false;
    }
    for (const anvil_instr_t *after = call->next; after != block->last; after = after->next) {
        if (after != combine)
            return false;
    }
    return true;
}

/* Whether `value`, defined in `block`, is f(args) or x op f(args) with
 * only that operation and `block`'s terminator after the call; fills the
 * site. */
static bool match_site(const anvil_func_t *func, const anvil_def_use_t *uses, anvil_block_t *block, anvil_value_t *value, tr_site_t *site)
{
    if (!value || value->kind != ANVIL_VAL_INSTR || value->data.instr->parent != block || use_count(uses, value) != 1)
        return false;
    anvil_instr_t *instr = value->data.instr;
    if (self_call(func, instr) && tail_position(block, instr, NULL, NULL)) {
        *site = (tr_site_t){.block = block, .call = instr};
        return true;
    }
    if (!accumulates(instr->op) || instr->num_operands != 2 || !anvil_type_is_integer(instr->result->type))
        return false;
    /* Either operand may be the tail call (fib(n - 1) + fib(n - 2): the
     * later one); the other is the operand the accumulator takes. */
    for (int side = 0; side < 2; side++) {
        anvil_value_t *candidate = instr->operands[side], *operand = instr->operands[1 - side];
        if (candidate->kind != ANVIL_VAL_INSTR || candidate == operand || !self_call(func, candidate->data.instr) ||
            candidate->data.instr->parent != block || use_count(uses, candidate) != 1 ||
            !tail_position(block, candidate->data.instr, instr, operand))
            continue;
        *site = (tr_site_t){.block = block, .call = candidate->data.instr, .combine = instr, .operand = operand};
        return true;
    }
    return false;
}

static size_t find_sites(anvil_func_t *func, const anvil_def_use_t *uses, tr_site_t *sites)
{
    size_t count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *ret = block->last;
        if (!ret || ret->op != ANVIL_OP_RET)
            continue;
        if (ret->num_operands == 0) {
            /* f(args); ret void */
            if (ret->prev && self_call(func, ret->prev) && count < TR_SITE_LIMIT &&
                (!ret->prev->result || use_count(uses, ret->prev->result) == 0))
                sites[count++] = (tr_site_t){.block = block, .call = ret->prev};
            continue;
        }
        anvil_value_t *value = ret->operands[0];
        if (count < TR_SITE_LIMIT && match_site(func, uses, block, value, &sites[count])) {
            count++;
            continue;
        }
        /* ret phi [W, B]...: each W built in a B that jumps here, the block
         * holding nothing else (a B turned into a jump skips the block). */
        anvil_instr_t *phi = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
        if (!phi || phi->op != ANVIL_OP_PHI || block->first != phi || phi->next != ret || use_count(uses, value) != 1)
            continue;
        for (size_t item = 0; item < phi->num_phi_incoming && count < TR_SITE_LIMIT; item++) {
            anvil_block_t *from = phi->phi_blocks[item];
            if (from->last && from->last->op == ANVIL_OP_BR && from->last->true_block == block &&
                match_site(func, uses, from, phi->operands[item], &sites[count])) {
                sites[count].phi = phi;
                count++;
            }
        }
    }
    return count;
}

/* Whether `block` ends in a value return the rewrite keeps: one that is
 * not a site's own (those become jumps). */
static bool combines_return(const anvil_block_t *block, const tr_site_t *sites, size_t count)
{
    const anvil_instr_t *ret = block->last;
    if (!ret || ret->op != ANVIL_OP_RET || ret->num_operands != 1)
        return false;
    for (size_t site = 0; site < count; site++) {
        if (sites[site].block == block && !sites[site].phi)
            return false;
    }
    return true;
}

anvil_pass_result_t anvil_pass_tail_recursion(anvil_func_t *func)
{
    if (!func || !func->owner_ctx)
        return ANVIL_PASS_RUN_ERROR;
    if (!func->entry || !func->value || !anvil_func_frame_reusable(func))
        return ANVIL_PASS_RUN_UNCHANGED;
    /* A branch back to the entry would bypass the header's PHIs, starting
     * the parameters and the accumulator over. */
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        if (anvil_opt_branches_to(block, func->entry))
            return ANVIL_PASS_RUN_UNCHANGED;
    }
    anvil_ctx_t *ctx = func->owner_ctx;
    anvil_def_use_t uses;
    if (!anvil_def_use_build(func, &uses))
        return ANVIL_PASS_RUN_ERROR;
    tr_site_t sites[TR_SITE_LIMIT];
    size_t found = find_sites(func, &uses, sites);
    anvil_def_use_destroy(&uses);
    /* The first combining return names the accumulator's operation; one
     * combining by another keeps its call. */
    anvil_op_t op = ANVIL_OP_ADD;
    bool accumulate = false;
    size_t count = 0;
    for (size_t site = 0; site < found; site++) {
        if (sites[site].combine && !accumulate) {
            op = sites[site].combine->op;
            accumulate = true;
        }
        if (!sites[site].combine || sites[site].combine->op == op)
            sites[count++] = sites[site];
    }
    if (!count)
        return ANVIL_PASS_RUN_UNCHANGED;
    /* A return PHI fed only by recursive returns would be unreachable. */
    for (size_t site = 0; site < count; site++) {
        size_t taken = 0;
        for (size_t other = 0; other < count; other++)
            taken += sites[site].phi && sites[other].phi == sites[site].phi;
        if (sites[site].phi && taken >= sites[site].phi->num_phi_incoming)
            return ANVIL_PASS_RUN_UNCHANGED;
    }
    anvil_type_t *result_type = func->type->data.func.ret;
    anvil_block_t *entry = func->entry;
    size_t returns = 0;
    for (anvil_block_t *block = func->blocks; accumulate && block; block = block->next)
        returns += combines_return(block, sites, count);

    /* Everything is made first: a failed allocation leaves the function
     * as it was.  Each PHI takes the entry and one value per site. */
    anvil_value_t *identity = accumulate ? anvil_opt_identity(ctx, op, result_type) : NULL;
    anvil_block_t *header = anvil_block_prepare(func, "tre.header");
    anvil_instr_t *jump = anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL);
    anvil_instr_t *acc = accumulate ? anvil_opt_make_phi(ctx, result_type, count + 1, "tre.acc") : NULL;
    anvil_instr_t **params = anvil_ctx_calloc(ctx, func->num_params + 1, sizeof(*params));
    anvil_instr_t **steps = anvil_ctx_calloc(ctx, count, sizeof(*steps));
    anvil_instr_t **results = anvil_ctx_calloc(ctx, returns + 1, sizeof(*results));
    anvil_instr_t **rets = anvil_ctx_calloc(ctx, returns + 1, sizeof(*rets));
    bool made = header && jump && params && steps && results && rets && (!accumulate || (identity && acc));
    for (size_t index = 0; made && index < func->num_params; index++) {
        params[index] = anvil_opt_make_phi(ctx, func->params[index]->type, count + 1, "tre.param");
        made = params[index] != NULL;
    }
    for (size_t site = 0; made && acc && site < count; site++) {
        if (!sites[site].operand)
            continue;
        steps[site] = anvil_opt_make_instr(ctx, op, result_type, acc->result, sites[site].operand, "tre.step");
        made = steps[site] != NULL;
    }
    size_t made_results = 0;
    for (anvil_block_t *block = func->blocks; made && block && made_results < returns; block = block->next) {
        if (!combines_return(block, sites, count))
            continue;
        rets[made_results] = block->last;
        results[made_results] = anvil_opt_make_instr(ctx, op, result_type, acc->result, block->last->operands[0], "tre.result");
        made = results[made_results++] != NULL;
    }
    if (!made) {
        free(params);
        free(steps);
        free(results);
        free(rets);
        return ANVIL_PASS_RUN_ERROR;
    }

    /* The entry's code moves to the header right after it; the entry
     * keeps only the jump there (names and the entry stay put). */
    anvil_func_insert_block_after(func, entry, header);
    header->first = entry->first;
    header->last = entry->last;
    entry->first = entry->last = NULL;
    for (anvil_instr_t *instr = header->first; instr; instr = instr->next)
        instr->parent = header;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr && instr->op == ANVIL_OP_PHI; instr = instr->next) {
            for (size_t item = 0; item < instr->num_phi_incoming; item++) {
                if (instr->phi_blocks[item] == entry)
                    instr->phi_blocks[item] = header;
            }
        }
    }
    for (size_t site = 0; site < count; site++) {
        if (sites[site].block == entry)
            sites[site].block = header;
    }
    jump->true_block = header;
    anvil_block_append_prepared(entry, jump);

    /* Parameters and the accumulator become header PHIs. */
    anvil_instr_t *anchor = header->first;
    for (size_t index = 0; index < func->num_params; index++) {
        anvil_value_t *param = func->params[index];
        anvil_opt_insert_before(anchor, params[index]);
        anvil_opt_replace_uses_in_func(func, param, params[index]->result);
        anvil_opt_phi_append(params[index], param, entry);
        /* An operand that is the parameter itself now reads its PHI. */
        for (size_t site = 0; site < count; site++) {
            if (sites[site].operand == param)
                sites[site].operand = params[index]->result;
        }
    }
    if (acc) {
        anvil_opt_insert_before(anchor, acc);
        anvil_opt_phi_append(acc, identity, entry);
    }

    /* Each recursive return jumps back with its arguments. */
    for (size_t index = 0; index < count; index++) {
        tr_site_t *site = &sites[index];
        anvil_instr_t *terminator = site->block->last;
        anvil_value_t *next_acc = acc ? acc->result : NULL;
        if (steps[index]) {
            steps[index]->operands[1] = site->operand;
            anvil_opt_insert_before(site->call, steps[index]);
            next_acc = steps[index]->result;
        }
        for (size_t param = 0; param < func->num_params; param++)
            anvil_opt_phi_append(params[param], site->call->operands[param + 1], site->block);
        if (acc)
            anvil_opt_phi_append(acc, next_acc, site->block);
        if (site->phi)
            anvil_opt_phi_remove_incoming(site->phi, site->block);
        terminator->op = ANVIL_OP_BR;
        terminator->num_operands = 0;
        anvil_branch_drop_weights(terminator);
        terminator->true_block = header;
        terminator->false_block = NULL;
        if (site->combine)
            anvil_opt_erase_instr(site->combine);
        anvil_opt_erase_instr(site->call);
    }

    /* Every other return combines what the jumps accumulated (its value
     * read again: a parameter it returned is now the header's PHI). */
    for (size_t index = 0; index < returns; index++) {
        results[index]->operands[1] = rets[index]->operands[0];
        anvil_opt_insert_before(rets[index], results[index]);
        rets[index]->operands[0] = results[index]->result;
    }
    free(params);
    free(steps);
    free(results);
    free(rets);
    anvil_func_invalidate_cfg(func);
    return ANVIL_PASS_RUN_CHANGED;
}
