/* Aggregates passed or returned by value through registers: where the
 * target moves one in register-sized parts (anvil_ctx_aggregate_register_parts,
 * from each ABI descriptor's classification), the function works on an
 * object of its own, copied part by part from or into the target's object
 * right at the boundary (at the entry for a parameter, before each return
 * for a result, around a call for its argument or result), so that SROA
 * splits it and the parts flow as scalars.  The target's object then holds
 * only a store and a load of each part in one block, which MachineIR
 * forwards before allocation (doc/BACKENDS.md), and no frame bytes remain. */
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>

/* Instructions one part's copy takes: the two addresses (a byte view, the
 * offset, the part's pointer type), the load and the store. */
enum { COPY_PER_PART = 8 };

typedef struct {
    anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS];
    size_t count;
    anvil_type_t *types[ANVIL_ABI_MAX_PARTS];
} part_list_t;

/* The parts of the object `pointer` points to (none: count 0); false only
 * when a part's type cannot be made. */
static bool part_list(anvil_ctx_t *ctx, anvil_cc_t cc, anvil_type_t *pointer, bool is_return, part_list_t *list)
{
    anvil_type_t *object = pointer && pointer->kind == ANVIL_TYPE_PTR ? pointer->data.pointee : NULL;
    list->count = object ? anvil_ctx_aggregate_register_parts(ctx, cc, object, is_return, list->parts) : 0;
    for (size_t index = 0; index < list->count; index++) {
        const anvil_abi_part_t *part = &list->parts[index];
        list->types[index] = part->fp ? (part->size == 4 ? anvil_type_f32(ctx) : anvil_type_f64(ctx)) : anvil_type_int_of_width(ctx, (unsigned)(8 * part->size), false);
        if (!list->types[index])
            return false;
    }
    return true;
}

/* The address of a part of the object `base` points to: a byte view of
 * it, moved by the part's offset, as a pointer to the part's type. */
static anvil_instr_t *part_address(anvil_ctx_t *ctx, anvil_value_t *base, const anvil_abi_part_t *part, anvil_type_t *type, anvil_instr_t **made,
                                   size_t *count)
{
    anvil_type_t *typed = anvil_type_ptr(ctx, type);
    if (!typed)
        return NULL;
    if (part->offset) {
        anvil_type_t *byte = anvil_type_u8(ctx);
        anvil_type_t *bytes = byte ? anvil_type_ptr(ctx, byte) : NULL;
        anvil_value_t *offset = anvil_const_i32(ctx, (int32_t)part->offset);
        anvil_instr_t *view = bytes ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, bytes, base, NULL, "part.bytes") : NULL;
        anvil_instr_t *at = view && offset ? anvil_opt_make_instr(ctx, ANVIL_OP_GEP, bytes, view->result, offset, "part.at") : NULL;
        if (!at)
            return NULL;
        at->aux_type = byte;
        made[(*count)++] = view;
        made[(*count)++] = at;
        base = at->result;
    }
    anvil_instr_t *address = anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, typed, base, NULL, "part.address");
    if (address)
        made[(*count)++] = address;
    return address;
}

/* The instructions copying every part from `from` to `to` (both pointers
 * to the aggregate), in order, into `made`. */
static bool copy_parts(anvil_ctx_t *ctx, const part_list_t *list, anvil_value_t *from, anvil_value_t *to, anvil_instr_t **made, size_t *count)
{
    for (size_t index = 0; index < list->count; index++) {
        anvil_instr_t *source = part_address(ctx, from, &list->parts[index], list->types[index], made, count);
        anvil_instr_t *value = source ? anvil_opt_make_instr(ctx, ANVIL_OP_LOAD, list->types[index], source->result, NULL, "part") : NULL;
        if (!value)
            return false;
        made[(*count)++] = value;
        anvil_instr_t *target = part_address(ctx, to, &list->parts[index], list->types[index], made, count);
        anvil_instr_t *store = target ? anvil_opt_make_instr(ctx, ANVIL_OP_STORE, ctx->type_void, value->result, target->result, NULL) : NULL;
        if (!store)
            return false;
        made[(*count)++] = store;
    }
    return true;
}

static anvil_instr_t *new_object(anvil_ctx_t *ctx, anvil_type_t *pointer)
{
    return anvil_instr_create(ctx, ANVIL_OP_ALLOCA, pointer, "part.object");
}

/* The entry's first instruction after its PHIs: where objects and the
 * copies of parameters go. */
static anvil_instr_t *entry_position(anvil_func_t *func)
{
    return anvil_opt_after_phis(func->entry->first);
}

static void insert_all(anvil_instr_t *position, anvil_instr_t **made, size_t count)
{
    for (size_t index = 0; index < count; index++)
        anvil_opt_insert_before(position, made[index]);
}

/* A parameter: the body works on its own object, a BYVAL copy filled at
 * the entry, an SRET result copied into the target's before each return. */
static bool expose_parameter(anvil_func_t *func, anvil_value_t *param, bool is_return, const part_list_t *list, bool *changed)
{
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_instr_t *position = entry_position(func);
    /* A copy at the entry runs once only where no branch returns there. */
    if (!position || (!is_return && anvil_opt_entered_from_other(func, func->entry, NULL)))
        return true;
    size_t sites = 1;
    if (is_return) {
        sites = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            sites += block->last && block->last->op == ANVIL_OP_RET;
        if (!sites)
            return true;
    }
    anvil_instr_t *object = new_object(ctx, param->type);
    anvil_instr_t **made = anvil_ctx_calloc(ctx, sites * list->count * COPY_PER_PART, sizeof(*made));
    size_t count = 0;
    bool ok = object && made;
    if (ok && !is_return)
        ok = copy_parts(ctx, list, param, object->result, made, &count);
    for (anvil_block_t *block = func->blocks; ok && is_return && block; block = block->next)
        if (block->last && block->last->op == ANVIL_OP_RET)
            ok = copy_parts(ctx, list, object->result, param, made, &count);
    if (!ok) {
        free(made);
        return false;
    }

    anvil_opt_replace_uses_in_func(func, param, object->result);
    anvil_opt_insert_before(position, object);
    if (!is_return)
        insert_all(position, made, count);
    size_t done = 0;
    for (anvil_block_t *block = func->blocks; is_return && block; block = block->next)
        if (block->last && block->last->op == ANVIL_OP_RET) {
            insert_all(block->last, made + done, count / sites);
            done += count / sites;
        }
    free(made);
    *changed = true;
    return true;
}

/* A call's declared argument `index`: the call passes an object of its own,
 * a BYVAL argument's parts copied into it just before the call, an SRET
 * result's copied out of it just after. */
static bool expose_argument(anvil_func_t *func, anvil_instr_t *call, size_t index, bool is_return, const part_list_t *list, bool *changed)
{
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_instr_t *position = entry_position(func);
    anvil_value_t *argument = call->operands[index + 1];
    if (!position || !call->next)
        return true;
    anvil_instr_t *object = new_object(ctx, argument->type);
    anvil_instr_t **made = anvil_ctx_calloc(ctx, list->count * COPY_PER_PART, sizeof(*made));
    size_t count = 0;
    if (!object || !made ||
        !(is_return ? copy_parts(ctx, list, object->result, argument, made, &count) : copy_parts(ctx, list, argument, object->result, made, &count))) {
        free(made);
        return false;
    }
    anvil_opt_insert_before(position, object);
    insert_all(is_return ? call->next : call, made, count);
    call->operands[index + 1] = object->result;
    free(made);
    *changed = true;
    return true;
}

bool anvil_opt_aggregate_registers(anvil_func_t *func, bool *changed)
{
    *changed = false;
    if (func->is_declaration || !func->entry || !func->type || func->type->kind != ANVIL_TYPE_FUNC)
        return true;
    anvil_ctx_t *ctx = func->parent->ctx;
    part_list_t list;
    for (size_t index = 0; index < func->num_params; index++) {
        anvil_param_attr_t attr = anvil_type_func_param_attr(func->type, index);
        if (attr == ANVIL_PARAM_PLAIN)
            continue;
        if (!part_list(ctx, func->type->data.func.cc, func->params[index]->type, attr == ANVIL_PARAM_SRET, &list) ||
            (list.count && !expose_parameter(func, func->params[index], attr == ANVIL_PARAM_SRET, &list, changed)))
            return false;
    }
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            anvil_type_t *callee = instr->op == ANVIL_OP_CALL && instr->num_operands ? anvil_sem_callee_func_type(instr->operands[0]) : NULL;
            for (size_t index = 0; callee && index < callee->data.func.num_params && index + 1 < instr->num_operands; index++) {
                anvil_param_attr_t attr = anvil_type_func_param_attr(callee, index);
                if (attr == ANVIL_PARAM_PLAIN)
                    continue;
                if (!part_list(ctx, instr->call_cc, instr->operands[index + 1]->type, attr == ANVIL_PARAM_SRET, &list) ||
                    (list.count && !expose_argument(func, instr, index, attr == ANVIL_PARAM_SRET, &list, changed)))
                    return false;
            }
        }
    return true;
}
