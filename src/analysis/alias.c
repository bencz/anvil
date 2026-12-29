#include "anvil/anvil_analysis.h"

/* The values one anvil_memory_object search holds at most. */
#define OBJECT_SEARCH_LIMIT 16

/* base + index * scale + offset, size bytes; index NULL: base + offset. */
typedef struct {
    const anvil_value_t *base;
    const anvil_value_t *index;
    size_t scale;
    int64_t offset;
    size_t size;
    bool bounded;
    bool local;
} memory_location_t;

static bool add_gep_offset(const anvil_instr_t *instr, int64_t *offset)
{
    if (instr->op == ANVIL_OP_STRUCT_GEP)
    {
        size_t field = (size_t)instr->operands[1]->data.u;
        if (field >= instr->aux_type->data.struc.num_fields)
            return false;

        size_t displacement = instr->aux_type->data.struc.offsets[field];
        return displacement <= INT64_MAX && anvil_gep_accumulate_offset(offset, (int64_t)displacement);
    }

    anvil_type_t *current = instr->aux_type;
    for (size_t index = 1; index < instr->num_operands; index++)
    {
        anvil_value_t *value = instr->operands[index];
        anvil_gep_step_t step;
        int64_t displacement;
        if (value->kind != ANVIL_VAL_CONST_INT || !anvil_gep_analyze_step(&current, value, index - 1, &step) ||
            !anvil_gep_const_step_offset(&step, value, &displacement) || !anvil_gep_accumulate_offset(offset, displacement))
            return false;
    }

    return true;
}

/* The address `pointer` is computed from by one step of address
 * arithmetic (a constant symbol address, a pointer bitcast, a GEP), or NULL. */
static const anvil_value_t *address_source(const anvil_value_t *pointer)
{
    if (pointer->kind == ANVIL_VAL_CONST_GEP || pointer->kind == ANVIL_VAL_CONST_SYMBOL_ADDR)
        return pointer->data.reloc.symbol;
    const anvil_instr_t *instr = pointer->kind == ANVIL_VAL_INSTR ? pointer->data.instr : NULL;
    if (!instr || !instr->num_operands)
        return NULL;
    if (instr->op == ANVIL_OP_GEP || instr->op == ANVIL_OP_STRUCT_GEP || (instr->op == ANVIL_OP_BITCAST && instr->operands[0]->type->kind == ANVIL_TYPE_PTR))
        return instr->operands[0];
    return NULL;
}

bool anvil_memory_index_distributes(const anvil_instr_t *term, size_t pointer_size)
{
    return term->result && (term->result->type->size == pointer_size || term->no_wrap);
}

bool anvil_memory_index_term(const anvil_instr_t *term, size_t scale, size_t pointer_size, int64_t *amount)
{
    const anvil_value_t *constant = term->num_operands == 2 ? term->operands[1] : NULL;
    if ((term->op != ANVIL_OP_ADD && term->op != ANVIL_OP_SUB) || !constant || constant->kind != ANVIL_VAL_CONST_INT ||
        !anvil_memory_index_distributes(term, pointer_size) || !scale || scale > (size_t)INT64_MAX)
        return false;
    unsigned bits = (unsigned)term->result->type->size * 8;
    if (!bits || bits > 64)
        return false;
    uint64_t raw = anvil_const_int_bits(constant);
    if (!term->result->type->is_signed && raw > (uint64_t)INT64_MAX)
        return false;
    int64_t value = term->result->type->is_signed ? anvil_opt_sign_extend(raw, bits) : (int64_t)raw;
    if (value == INT64_MIN || (value < 0 ? -value : value) > INT64_MAX / (int64_t)scale)
        return false;
    *amount = term->op == ANVIL_OP_SUB ? -value : value;
    return true;
}

bool anvil_memory_variable_index(const anvil_instr_t *instr, int64_t *offset, const anvil_value_t **index, size_t *scale)
{
    if (instr->op != ANVIL_OP_GEP || instr->num_operands < 2)
        return false;
    anvil_type_t *current = instr->aux_type;
    size_t last = instr->num_operands - 1;
    int64_t total = *offset;
    for (size_t position = 1; position < last; position++)
    {
        anvil_gep_step_t step;
        int64_t displacement;
        if (!anvil_gep_analyze_step(&current, instr->operands[position], position - 1, &step) ||
            !anvil_gep_const_step_offset(&step, instr->operands[position], &displacement) || !anvil_gep_accumulate_offset(&total, displacement))
            return false;
    }
    const anvil_value_t *value = instr->operands[last];
    anvil_gep_step_t step;
    if (value->kind == ANVIL_VAL_CONST_INT || !anvil_gep_analyze_step(&current, value, last - 1, &step) || step.kind != ANVIL_GEP_STEP_SCALE ||
        !step.amount || step.amount > (size_t)INT64_MAX)
        return false;
    size_t pointer_size = value->owner_ctx ? value->owner_ctx->data_layout.pointer.size : 8;
    int64_t amount;
    while (value->kind == ANVIL_VAL_INSTR && anvil_memory_index_term(value->data.instr, step.amount, pointer_size, &amount) &&
           anvil_gep_accumulate_offset(&total, amount * (int64_t)step.amount))
        value = value->data.instr->operands[0];
    *offset = total;
    *index = value;
    *scale = step.amount;
    return true;
}

/* `peel`: a GEP with one variable index records it (anvil_memory_variable_index)
 * instead of becoming the root. */
static bool describe_location(const anvil_value_t *pointer, size_t size, bool peel, memory_location_t *location)
{
    if (!pointer || !size)
        return false;

    *location = (memory_location_t){ .base = pointer, .size = size };
    for (;;)
    {
        const anvil_value_t *base = location->base;
        bool constant = base->kind == ANVIL_VAL_CONST_GEP || base->kind == ANVIL_VAL_CONST_SYMBOL_ADDR;
        if (constant && !base->data.reloc.symbol)
            return false;
        const anvil_value_t *source = address_source(base);
        if (!source)
            break;
        if (constant)
        {
            if (!anvil_gep_accumulate_offset(&location->offset, base->data.reloc.addend))
                return false;
        }
        else if (base->data.instr->op != ANVIL_OP_BITCAST)
        {
            /* A variable index: this address is the root, constant offsets
             * from it still apart; or, peeled, the index joins the location
             * (add_gep_offset stops there with the constant steps before it
             * added: variable_index starts over). */
            int64_t offset = location->offset;
            if (!add_gep_offset(base->data.instr, &offset)) {
                offset = location->offset;
                if (!peel || location->index || !anvil_memory_variable_index(base->data.instr, &offset, &location->index, &location->scale))
                    break;
            }
            location->offset = offset;
        }
        location->base = source;
    }

    const anvil_value_t *base = location->base;
    location->local = base->kind == ANVIL_VAL_INSTR && base->data.instr->op == ANVIL_OP_ALLOCA && !base->data.instr->num_operands;
    if (location->index)
        return true;
    anvil_type_t *object = anvil_sem_memory_object_type(base);
    const anvil_arch_info_t *architecture = anvil_ctx_get_arch_info(pointer->owner_ctx);
    int64_t least = 0, greatest = 0;
    if (architecture && architecture->addr_bits > 1 && architecture->addr_bits <= 64)
        anvil_opt_int_limits((unsigned)architecture->addr_bits, false, &least, &greatest);
    uint64_t maximum_object = (uint64_t)greatest;
    if ((location->local || base->kind == ANVIL_VAL_GLOBAL) && object && location->offset >= 0 &&
        object->size <= maximum_object && (uint64_t)location->offset <= object->size && size <= object->size - (size_t)location->offset)
        location->bounded = true;

    return true;
}

/* An object of its own: a global variable or a stack allocation. */
static bool identified_object(const anvil_value_t *base)
{
    return base->kind == ANVIL_VAL_GLOBAL || (base->kind == ANVIL_VAL_INSTR && base->data.instr->op == ANVIL_OP_ALLOCA);
}

bool anvil_memory_offset(const anvil_value_t *pointer, const anvil_value_t **root, int64_t *offset)
{
    memory_location_t location;
    if (!root || !offset || !describe_location(pointer, 1, false, &location))
        return false;
    *root = location.base;
    *offset = location.offset;
    return true;
}

bool anvil_memory_indexed_offset(const anvil_value_t *pointer, anvil_memory_address_t *address)
{
    memory_location_t location;
    if (!address || !describe_location(pointer, 1, true, &location))
        return false;
    *address = (anvil_memory_address_t){location.base, location.index, location.index ? location.scale : 0, location.offset};
    return true;
}

const anvil_value_t *anvil_memory_root(const anvil_value_t *pointer)
{
    for (const anvil_value_t *source; pointer && (source = address_source(pointer));)
        pointer = source;
    return pointer;
}

/* The values `pointer` may be based on (anvil_memory_root on each path through PHIs and selects; a cycle back to a merge
 * adds nothing), at most OBJECT_SEARCH_LIMIT of them in `roots`: false when there are more, or more merges than the
 * search holds. */
static bool pointer_roots(const anvil_value_t *pointer, const anvil_value_t **roots, size_t *count)
{
    const anvil_value_t *pending[OBJECT_SEARCH_LIMIT], *merges[OBJECT_SEARCH_LIMIT];
    size_t waiting = 0, merge_count = 0;
    *count = 0;
    pending[waiting++] = pointer;
    while (waiting) {
        const anvil_value_t *root = anvil_memory_root(pending[--waiting]);
        const anvil_instr_t *merge = root->kind == ANVIL_VAL_INSTR ? root->data.instr : NULL;
        bool phi = merge && (merge->op == ANVIL_OP_PHI || merge->op == ANVIL_OP_SELECT);
        const anvil_value_t **seen = phi ? merges : roots;
        size_t *seen_count = phi ? &merge_count : count;
        bool known = false;
        for (size_t item = 0; item < *seen_count; item++)
            known |= seen[item] == root;
        if (known)
            continue;
        if (*seen_count == OBJECT_SEARCH_LIMIT)
            return false;
        seen[(*seen_count)++] = root;
        for (size_t operand = merge && merge->op == ANVIL_OP_SELECT ? 1 : 0; phi && operand < merge->num_operands; operand++) {
            if (waiting == OBJECT_SEARCH_LIMIT)
                return false;
            pending[waiting++] = merge->operands[operand];
        }
    }
    return true;
}

const anvil_value_t *anvil_memory_object(const anvil_value_t *pointer)
{
    const anvil_value_t *roots[OBJECT_SEARCH_LIMIT];
    size_t count;
    if (!pointer || !pointer_roots(pointer, roots, &count) || count != 1)
        return NULL;
    return identified_object(roots[0]) ? roots[0] : NULL;
}

bool anvil_memory_based_on(const anvil_value_t *pointer, const anvil_value_t *object)
{
    const anvil_value_t *roots[OBJECT_SEARCH_LIMIT];
    size_t count;
    if (!pointer || !pointer->type || pointer->type->kind != ANVIL_TYPE_PTR)
        return false;
    if (!pointer_roots(pointer, roots, &count))
        return true;
    for (size_t index = 0; index < count; index++) {
        if (roots[index] == object)
            return true;
    }
    return false;
}

/* Whether operand `operand` of `instr` uses an address without letting it out: the address of an access, the source of
 * address arithmetic or a compare's operand; with `uses` (ANVIL_MEMORY_HIDDEN_*), a PHI or a select (whose result is an
 * address too) and any range of a block operation, else only a fill's destination. */
static bool keeps_address(const anvil_instr_t *instr, size_t operand, unsigned uses)
{
    switch (instr->op) {
    case ANVIL_OP_LOAD:
        return operand == 0;
    case ANVIL_OP_STORE:
        return operand == 1;
    case ANVIL_OP_GEP:
    case ANVIL_OP_STRUCT_GEP:
        return operand == 0;
    case ANVIL_OP_BITCAST:
        return instr->result && instr->result->type->kind == ANVIL_TYPE_PTR;
    case ANVIL_OP_PHI:
    case ANVIL_OP_SELECT:
        return (uses & ANVIL_MEMORY_HIDDEN_MERGES) != 0;
    case ANVIL_OP_MEM_FILL:
        return (uses & ANVIL_MEMORY_HIDDEN_BLOCKS) ? operand != ANVIL_MEM_OPERAND_SIZE : operand == ANVIL_MEM_OPERAND_DST;
    default:
        if (anvil_op_is_mem(instr->op))
            return (uses & ANVIL_MEMORY_HIDDEN_BLOCKS) && operand != ANVIL_MEM_OPERAND_SIZE;
        return anvil_op_is_compare(instr->op);
    }
}

bool anvil_memory_hidden_with(const anvil_value_t *object, unsigned uses)
{
    const anvil_instr_t *allocation = object && object->kind == ANVIL_VAL_INSTR ? object->data.instr : NULL;
    if (!allocation || allocation->op != ANVIL_OP_ALLOCA || !allocation->parent || !allocation->parent->parent)
        return false;
    for (const anvil_block_t *block = allocation->parent->parent->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                if (!keeps_address(instr, operand, uses) && anvil_memory_based_on(instr->operands[operand], object))
                    return false;
            }
        }
    }
    return true;
}

bool anvil_memory_hidden(const anvil_value_t *object)
{
    return anvil_memory_hidden_with(object, ANVIL_MEMORY_HIDDEN_MERGES | ANVIL_MEMORY_HIDDEN_BLOCKS);
}

bool anvil_memory_distinct_objects(const anvil_value_t *first, const anvil_value_t *second)
{
    const anvil_value_t *one = anvil_memory_object(first), *other = one ? anvil_memory_object(second) : NULL;
    return other && one != other;
}

bool anvil_memory_read_only(const anvil_value_t *pointer)
{
    const anvil_value_t *object = anvil_memory_object(pointer);
    return object && anvil_global_is_constant(object);
}

static bool reads_operand(const anvil_instr_t *instr, size_t operand)
{
    switch (instr->op) {
    case ANVIL_OP_LOAD:
        return operand == 0;
    case ANVIL_OP_MEM_COPY:
    case ANVIL_OP_MEM_MOVE:
        return operand == 1;
    case ANVIL_OP_MEM_COMPARE:
        return operand < 2;
    case ANVIL_OP_CALL:
        /* A by-value argument: the call passes a copy of the object. */
        return operand > 0 && anvil_call_arg_attr(instr, anvil_sem_callee_func_type(instr->operands[0]), operand - 1) == ANVIL_PARAM_BYVAL;
    default:
        return false;
    }
}

bool anvil_memory_only_read(const anvil_func_t *func, const anvil_value_t *pointer)
{
    if (!func || !pointer)
        return false;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                const anvil_value_t *value = instr->operands[operand];
                if (!value || !value->type || value->type->kind != ANVIL_TYPE_PTR || anvil_memory_root(value) != pointer)
                    continue;
                bool arithmetic = operand == 0 && instr->result && instr->result->type->kind == ANVIL_TYPE_PTR && address_source(instr->result) == value;
                if (!arithmetic && !reads_operand(instr, operand))
                    return false;
            }
        }
    }
    return true;
}

bool anvil_memory_cannot_fault(const anvil_value_t *pointer, size_t size)
{
    const anvil_value_t *object;
    size_t offset;
    if (!anvil_memory_bounded_range(pointer, size, &object, &offset))
        return false;
    return object->kind != ANVIL_VAL_GLOBAL || !object->data.global.is_declaration || object->data.global.linkage != ANVIL_LINK_WEAK;
}

bool anvil_memory_call_touches(const anvil_instr_t *call, const anvil_value_t *pointer, bool write)
{
    unsigned effects = anvil_instr_call_effects(call);
    if (!(effects & (write ? ANVIL_EFFECT_WRITE_MEMORY : ANVIL_EFFECT_READ_MEMORY)) || (write && anvil_memory_read_only(pointer)))
        return false;
    if (effects & ANVIL_EFFECT_OTHER_MEMORY)
        return true;
    for (size_t operand = 1; operand < call->num_operands; operand++) {
        const anvil_value_t *argument = call->operands[operand];
        if (argument->type && argument->type->kind == ANVIL_TYPE_PTR && !anvil_memory_distinct_objects(pointer, argument))
            return true;
    }
    return false;
}

bool anvil_memory_bounded_range(const anvil_value_t *pointer, size_t size, const anvil_value_t **object, size_t *offset)
{
    memory_location_t location;
    if (!object || !offset || !describe_location(pointer, size, false, &location) || !location.bounded)
        return false;

    *object = location.base;
    *offset = (size_t)location.offset;
    return true;
}

/* Where a range of `size` bytes from `offset` ends (an unknown size: as far as anything reaches). */
static int64_t range_end(int64_t offset, size_t size)
{
    if (size == ANVIL_MEMORY_SIZE_UNKNOWN || size > (size_t)INT64_MAX || offset > INT64_MAX - (int64_t)size)
        return INT64_MAX;
    return offset + (int64_t)size;
}

/* One value, or two integer constants that are one address. */
static bool same_value(const anvil_value_t *first, const anvil_value_t *second)
{
    return first == second || (first && second && first->kind == ANVIL_VAL_CONST_INT && second->kind == ANVIL_VAL_CONST_INT &&
                               first->data.i == second->data.i);
}

/* One base and one index value at one scale: the locations differ only by
 * their constant offsets, the rule anvil_memory_within and the MUST and
 * range answers of anvil_memory_alias share. */
static bool one_space(const memory_location_t *first, const memory_location_t *second)
{
    return same_value(first->base, second->base) && first->index == second->index && first->scale == second->scale;
}

bool anvil_memory_within(const anvil_value_t *outer, size_t outer_size, const anvil_value_t *inner, size_t inner_size, size_t *offset)
{
    if (outer_size == ANVIL_MEMORY_SIZE_UNKNOWN || inner_size == ANVIL_MEMORY_SIZE_UNKNOWN)
        return false;
    if (outer && same_value(outer, inner) && inner_size && inner_size <= outer_size) {
        *offset = 0;
        return true;
    }
    memory_location_t first;
    memory_location_t second;
    if (!describe_location(outer, outer_size, true, &first) || !describe_location(inner, inner_size, true, &second) ||
        !one_space(&first, &second) || second.offset < first.offset)
        return false;
    uint64_t start = (uint64_t)second.offset - (uint64_t)first.offset;
    if (start > outer_size || inner_size > outer_size - (size_t)start)
        return false;
    *offset = (size_t)start;
    return true;
}

/* *overlap: the answer MAY rests on ranges known to share bytes. */
static anvil_alias_result_t location_alias(const anvil_value_t *left, size_t left_size, const anvil_value_t *right, size_t right_size, bool *overlap)
{
    *overlap = false;
    bool known = left_size != ANVIL_MEMORY_SIZE_UNKNOWN && right_size != ANVIL_MEMORY_SIZE_UNKNOWN;
    if (left && same_value(left, right) && left_size && left_size == right_size && known)
        return ANVIL_ALIAS_MUST;

    memory_location_t first;
    memory_location_t second;
    if (!describe_location(left, left_size, true, &first) || !describe_location(right, right_size, true, &second))
        return ANVIL_ALIAS_MAY;

    bool same = one_space(&first, &second);
    if (same && first.offset == second.offset && first.size == second.size && known)
        return ANVIL_ALIAS_MUST;
    /* Constant offsets from one pointer value, or from one base and one
     * index value: the ranges decide, whatever it points into.  (One value:
     * compared where one access dominates the other, or along paths that do
     * not define it again, it holds the same address at both.) */
    if (same) {
        int64_t first_end = range_end(first.offset, first.size), second_end = range_end(second.offset, second.size);
        *overlap = first_end > second.offset && second_end > first.offset;
        return *overlap ? ANVIL_ALIAS_MAY : ANVIL_ALIAS_NO;
    }
    if (anvil_memory_distinct_objects(first.base, second.base))
        return ANVIL_ALIAS_NO;
    if (!first.bounded || !second.bounded || first.index || second.index)
        return ANVIL_ALIAS_MAY;

    if (first.base != second.base)
        return first.local || second.local ? ANVIL_ALIAS_NO : ANVIL_ALIAS_MAY;

    size_t first_start = (size_t)first.offset;
    size_t second_start = (size_t)second.offset;
    *overlap = first_start < second_start ? first.size > second_start - first_start : second.size > first_start - second_start;
    return *overlap ? ANVIL_ALIAS_MAY : ANVIL_ALIAS_NO;
}

anvil_alias_result_t anvil_memory_alias(const anvil_value_t *left, size_t left_size, const anvil_value_t *right, size_t right_size)
{
    bool overlap;
    return location_alias(left, left_size, right, right_size, &overlap);
}

bool anvil_alias_class_contains(const anvil_alias_class_t *outer, const anvil_alias_class_t *inner)
{
    if (!outer || !inner || outer->root != inner->root)
        return false;
    while (inner->depth > outer->depth)
        inner = inner->parent;
    return inner == outer;
}

bool anvil_alias_classes_disjoint(const anvil_alias_class_t *first, const anvil_alias_class_t *second)
{
    return first && second && first->root == second->root && !anvil_alias_class_contains(first, second) && !anvil_alias_class_contains(second, first);
}

anvil_alias_result_t anvil_memory_alias_class(const anvil_value_t *store, size_t store_size, const anvil_alias_class_t *store_class,
                                              const anvil_value_t *load, size_t load_size, const anvil_alias_class_t *load_class)
{
    bool overlap;
    anvil_alias_result_t result = location_alias(store, store_size, load, load_size, &overlap);
    return result == ANVIL_ALIAS_MAY && !overlap && anvil_alias_classes_disjoint(store_class, load_class) ? ANVIL_ALIAS_NO : result;
}

bool anvil_memory_block_range(const anvil_instr_t *instr, size_t operand, const anvil_value_t **pointer, size_t *size)
{
    if (!anvil_op_is_mem(instr->op) || instr->num_operands != 3 || operand > ANVIL_MEM_OPERAND_SRC ||
        (operand == ANVIL_MEM_OPERAND_SRC && !anvil_mem_op_reads_source(instr->op)))
        return false;
    const anvil_value_t *bytes = instr->operands[ANVIL_MEM_OPERAND_SIZE];
    *pointer = instr->operands[operand];
    *size = ANVIL_MEMORY_SIZE_UNKNOWN;
    if (bytes->kind == ANVIL_VAL_CONST_INT && anvil_const_int_bits(bytes) < ANVIL_MEMORY_SIZE_UNKNOWN)
        *size = (size_t)anvil_const_int_bits(bytes);
    return true;
}

bool anvil_memory_block_touches(const anvil_instr_t *instr, const anvil_value_t *pointer, size_t size, bool write)
{
    if (!anvil_op_is_mem(instr->op) || (write && (!anvil_mem_op_writes(instr->op) || anvil_memory_read_only(pointer))))
        return false;
    for (size_t operand = ANVIL_MEM_OPERAND_DST; operand <= ANVIL_MEM_OPERAND_SRC; operand++) {
        bool written = operand == ANVIL_MEM_OPERAND_DST && anvil_mem_op_writes(instr->op);
        const anvil_value_t *range;
        size_t bytes;
        if (written != write || !anvil_memory_block_range(instr, operand, &range, &bytes))
            continue;
        if (bytes && anvil_memory_alias(range, bytes, pointer, size ? size : ANVIL_MEMORY_SIZE_UNKNOWN) != ANVIL_ALIAS_NO)
            return true;
    }
    return false;
}

bool anvil_memory_covers(const anvil_value_t *outer, size_t outer_size, const anvil_value_t *inner, size_t inner_size)
{
    size_t offset;
    return anvil_memory_within(outer, outer_size, inner, inner_size, &offset);
}

bool anvil_memory_access_range(const anvil_instr_t *instr, anvil_value_t **pointer, size_t *size, bool *write)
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

bool anvil_memory_instr_touches(const anvil_instr_t *instr, const anvil_value_t *pointer, size_t size, const anvil_alias_class_t *location_class,
                                unsigned query, unsigned escaping)
{
    bool reads = (query & ANVIL_MEMORY_READS) != 0, writes = (query & ANVIL_MEMORY_WRITES) != 0;
    if (!instr || (!reads && (!writes || anvil_memory_read_only(pointer))))
        return false;
    if (anvil_op_is_atomic(instr->op) || ((query & ANVIL_MEMORY_VOLATILE) && instr->memory_access.is_volatile))
        return true;
    if (instr->op == ANVIL_OP_CALL)
        return (anvil_instr_call_effects(instr) & escaping) || (reads && anvil_memory_call_touches(instr, pointer, false)) ||
               (writes && anvil_memory_call_touches(instr, pointer, true));
    if (anvil_op_is_mem(instr->op))
        return (reads && anvil_memory_block_touches(instr, pointer, size, false)) || (writes && anvil_memory_block_touches(instr, pointer, size, true));
    anvil_value_t *address;
    size_t bytes;
    bool write;
    if (!anvil_memory_access_range(instr, &address, &bytes, &write) || !(write ? writes : reads))
        return false;
    if (anvil_op_is_masked_access(instr->op))
        return anvil_memory_alias(address, bytes, pointer, size) != ANVIL_ALIAS_NO;
    if (write)
        return anvil_memory_alias_class(address, bytes, instr->memory_access.alias_class, pointer, size, location_class) != ANVIL_ALIAS_NO;
    return anvil_memory_alias_class(pointer, size, location_class, address, bytes, instr->memory_access.alias_class) != ANVIL_ALIAS_NO;
}
