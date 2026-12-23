/* Split nonescaping aggregates accessed through constant addresses into one
 * scalar per accessed range.  Pointer bitcasts keep the offset.  Scalar
 * accesses of one size at one offset share a slice whatever their types
 * (integers of either signedness, floating point, pointers: a copy of a
 * struct in words reads the fields its code writes), the other types' loads
 * and stores going through a value bitcast.  An access spanning several
 * slices (a register-sized piece of a small struct, the fields narrower)
 * assembles them: a load ors their bits together at their places in the
 * target's byte order, a store takes each slice's bits out of its value;
 * a store must cover whole slices without gaps, a load reads the bytes no
 * slice holds as zero. */
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>

typedef struct {
    anvil_value_t *pointer;
    size_t offset;
    size_t range;       /* accessed range, SIZE_MAX: an address only */
} aggregate_address_t;

/* A range [offset, offset + size) some load or store accesses.  A slice
 * contains no other range and becomes one scalar allocation; the other
 * ranges are wide accesses over the slices inside them. */
typedef struct {
    size_t offset;
    size_t size;
    anvil_type_t *type;
    anvil_instr_t *allocation;
    bool slice;
    bool stored;
    bool bits_stored;   /* by a store of a type other than a floating one */
} aggregate_range_t;

/* A load or store that does not access its slice with the slice's type:
 * the instructions made beforehand replace it.  A store's first one reads
 * the stored value (set when applied); a load's uses take `value`. */
typedef struct {
    anvil_instr_t *access;
    anvil_instr_t **made;
    size_t count;
    anvil_value_t *value;
} aggregate_rewrite_t;

typedef struct {
    aggregate_address_t *addresses;
    aggregate_range_t *ranges;
    aggregate_rewrite_t *rewrites;
    size_t address_count;
    size_t range_count;
    size_t rewrite_count;
    size_t capacity;
    size_t object_size;
    bool big_endian;
} aggregate_plan_t;

/* Instructions a wide access makes per slice (a load: load, conversion,
 * extension, shift, or; a store: shift, truncation, conversion, store) and
 * besides them (the value's or the result's conversion). */
enum { WIDE_PER_SLICE = 5, WIDE_EXTRA = 1 };

static bool address_offset(const anvil_instr_t *instr, size_t base, size_t *offset)
{
    if (base > INT64_MAX)
        return false;

    int64_t total = (int64_t)base;
    if (instr->op == ANVIL_OP_STRUCT_GEP)
    {
        size_t field = (size_t)instr->operands[1]->data.u;
        if (field >= instr->aux_type->data.struc.num_fields)
            return false;

        size_t displacement = instr->aux_type->data.struc.offsets[field];
        if (displacement > INT64_MAX || !anvil_gep_accumulate_offset(&total, (int64_t)displacement))
            return false;
    }
    else
    {
        anvil_type_t *current = instr->aux_type;
        for (size_t index = 1; index < instr->num_operands; index++)
        {
            anvil_value_t *value = instr->operands[index];
            anvil_gep_step_t step;
            int64_t displacement;
            if (value->kind != ANVIL_VAL_CONST_INT || !anvil_gep_analyze_step(&current, value, index - 1, &step) ||
                !anvil_gep_const_step_offset(&step, value, &displacement) || !anvil_gep_accumulate_offset(&total, displacement))
                return false;
        }
    }

    if (total < 0 || (uint64_t)total > SIZE_MAX)
        return false;

    *offset = (size_t)total;
    return true;
}

static bool scalar_access_type(const anvil_type_t *type)
{
    return type && ((type->kind >= ANVIL_TYPE_I1 && type->kind <= ANVIL_TYPE_F64) || type->kind == ANVIL_TYPE_PTR);
}

/* The range an access of the address's type covers, added when new. */
static bool register_access(aggregate_plan_t *plan, aggregate_address_t *address, bool store)
{
    anvil_type_t *type = address->pointer->type->data.pointee;
    if (!scalar_access_type(type) || address->offset > plan->object_size || type->size > plan->object_size - address->offset)
        return false;

    size_t index = 0;
    while (index < plan->range_count && (plan->ranges[index].offset != address->offset || plan->ranges[index].size != type->size))
        index++;
    if (index == plan->range_count)
    {
        if (plan->range_count == plan->capacity)
            return false;
        plan->ranges[plan->range_count++] = (aggregate_range_t){ .offset = address->offset, .size = type->size };
    }

    /* A boolean shares its range only with booleans.  The range keeps a
     * floating or pointer type over an integer one: the integer accesses
     * are the copies (in words); integer_slices may override it. */
    aggregate_range_t *range = &plan->ranges[index];
    if (range->type && (range->type->kind == ANVIL_TYPE_I1) != (type->kind == ANVIL_TYPE_I1))
        return false;
    if (!range->type || (anvil_type_is_integer(range->type) && range->type->kind != ANVIL_TYPE_I1 && !anvil_type_is_integer(type)))
        range->type = type;
    range->stored |= store;
    range->bits_stored |= store && !anvil_type_is_floating(type);
    address->range = index;
    return true;
}

/* The addresses `instr` derives from address `address_index` of the plan,
 * and the accesses through it; false when it reads the address otherwise. */
static bool collect_address_reader(aggregate_plan_t *plan, size_t address_index, anvil_instr_t *instr)
{
    aggregate_address_t *address = &plan->addresses[address_index];
    for (size_t operand = 0; operand < instr->num_operands; operand++)
    {
        if (instr->operands[operand] != address->pointer)
            continue;

        if (instr->op == ANVIL_OP_BITCAST && operand == 0 && instr->result && instr->result->type->kind == ANVIL_TYPE_PTR)
        {
            if (plan->address_count == plan->capacity)
                return false;
            plan->addresses[plan->address_count++] = (aggregate_address_t){ .pointer = instr->result, .offset = address->offset, .range = SIZE_MAX };
        }
        else if ((instr->op == ANVIL_OP_GEP || instr->op == ANVIL_OP_STRUCT_GEP) && operand == 0)
        {
            size_t offset;
            if (plan->address_count == plan->capacity || !address_offset(instr, address->offset, &offset) || offset > plan->object_size)
                return false;

            plan->addresses[plan->address_count++] = (aggregate_address_t){ .pointer = instr->result, .offset = offset, .range = SIZE_MAX };
        }
        else if ((instr->op == ANVIL_OP_LOAD && operand == 0) || (instr->op == ANVIL_OP_STORE && operand == 1))
        {
            if (instr->memory_access.is_volatile || !register_access(plan, address, instr->op == ANVIL_OP_STORE))
                return false;
        }
        else
        {
            /* Address identity, escapes, bulk copies and reinterpretation
             * may observe layout or aliasing that splitting would change. */
            return false;
        }
    }
    return true;
}

static bool collect_address_users(anvil_func_t *func, anvil_opt_uses_t *uses, aggregate_plan_t *plan, size_t address_index)
{
    const anvil_value_t *pointer = plan->addresses[address_index].pointer;
    bool indexed = false;
    size_t cursor = 0;
    for (anvil_instr_t *reader; (reader = anvil_opt_uses_next_reader(uses, pointer, &cursor, &indexed));)
    {
        if (!collect_address_reader(plan, address_index, reader))
            return false;
    }
    if (indexed)
        return true;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (!collect_address_reader(plan, address_index, instr))
                return false;
    return true;
}

static bool range_inside(const aggregate_range_t *inner, const aggregate_range_t *outer)
{
    return inner->offset >= outer->offset && inner->offset + inner->size <= outer->offset + outer->size;
}

/* The slices are the ranges with no other range inside; ranges overlap only
 * by containment.  A wide range holds no boolean and, when stored, is
 * covered by its slices without a gap. */
static bool partition_ranges(aggregate_plan_t *plan)
{
    for (size_t a = 0; a < plan->range_count; a++)
    {
        aggregate_range_t *range = &plan->ranges[a];
        range->slice = true;
        for (size_t b = 0; b < plan->range_count; b++)
        {
            const aggregate_range_t *other = &plan->ranges[b];
            bool overlap = range->offset < other->offset + other->size && other->offset < range->offset + range->size;
            if (a == b || !overlap)
                continue;
            if (!range_inside(other, range) && !range_inside(range, other))
                return false;
            if (range_inside(other, range))
                range->slice = false;
        }
    }

    for (size_t a = 0; a < plan->range_count; a++)
    {
        const aggregate_range_t *range = &plan->ranges[a];
        if (range->slice)
            continue;
        size_t covered = 0;
        for (size_t b = 0; b < plan->range_count; b++)
        {
            const aggregate_range_t *slice = &plan->ranges[b];
            if (!slice->slice || !range_inside(slice, range))
                continue;
            if (slice->type->kind == ANVIL_TYPE_I1)
                return false;
            covered += slice->size;
        }
        if (range->type->kind == ANVIL_TYPE_I1 || (range->stored && covered != range->size))
            return false;
    }
    return true;
}

/* Where floating registers need not keep every bit pattern (the CPU lacks
 * the architecture's exact_float_features), a floating slice that a store
 * of another type writes (an integer or a pointer of its size, or a wider
 * access over it) holds its bytes as an integer. */
static bool integer_slices(anvil_ctx_t *ctx, const anvil_arch_info_t *arch, aggregate_plan_t *plan)
{
    if (!arch || anvil_ctx_has_feature(ctx, arch->exact_float_features))
        return true;
    for (size_t a = 0; a < plan->range_count; a++)
    {
        aggregate_range_t *slice = &plan->ranges[a];
        if (!slice->slice || !anvil_type_is_floating(slice->type))
            continue;
        bool bits = slice->bits_stored;
        for (size_t b = 0; b < plan->range_count && !bits; b++)
            bits = !plan->ranges[b].slice && plan->ranges[b].stored && range_inside(slice, &plan->ranges[b]);
        if (!bits)
            continue;
        slice->type = anvil_type_int_of_width(ctx, (unsigned)(8 * slice->size), false);
        if (!slice->type)
            return false;
    }
    return true;
}

/* Detached instruction recorded in a rewrite (NULL on failure). */
static anvil_instr_t *made(anvil_ctx_t *ctx, aggregate_rewrite_t *rewrite, anvil_op_t op, anvil_type_t *type, anvil_value_t *first, anvil_value_t *second,
                           const char *name)
{
    anvil_instr_t *instr = anvil_opt_make_instr(ctx, op, type, first, second, name);
    if (instr)
        rewrite->made[rewrite->count++] = instr;
    return instr;
}

/* The integer conversion of a scalar to or from the unsigned integer of
 * its size: a bitcast, or for a pointer PTRTOINT / INTTOPTR. */
static anvil_op_t integer_conversion(const anvil_type_t *type, bool to_integer)
{
    if (type->kind == ANVIL_TYPE_PTR)
        return to_integer ? ANVIL_OP_PTRTOINT : ANVIL_OP_INTTOPTR;
    return ANVIL_OP_BITCAST;
}

/* The conversion between two scalars of one size: PTRTOINT / INTTOPTR
 * between a pointer and an integer, else a bitcast. */
static anvil_op_t scalar_conversion(anvil_type_t *from, anvil_type_t *to)
{
    if (anvil_type_is_integer(to))
        return integer_conversion(from, true);
    return anvil_type_is_integer(from) ? integer_conversion(to, false) : ANVIL_OP_BITCAST;
}

/* An access converted between its own type and the slice's: a load of the
 * slice and a conversion, or a conversion of the value and a store of it. */
static bool prepare_conversion(anvil_ctx_t *ctx, aggregate_rewrite_t *rewrite, const aggregate_range_t *slice)
{
    anvil_instr_t *access = rewrite->access;
    anvil_value_t *allocation = slice->allocation->result;
    if (access->op == ANVIL_OP_LOAD)
    {
        anvil_instr_t *load = made(ctx, rewrite, ANVIL_OP_LOAD, slice->type, allocation, NULL, "scalarized.load");
        if (!load || !anvil_instr_copy_attributes(load, access))
            return false;
        anvil_instr_t *cast = made(ctx, rewrite, scalar_conversion(slice->type, access->result->type), access->result->type, load->result, NULL,
                                   "scalarized.value");
        rewrite->value = cast ? cast->result : NULL;
        return cast != NULL;
    }
    anvil_instr_t *cast = made(ctx, rewrite, scalar_conversion(access->operands[0]->type, slice->type), slice->type, NULL, NULL, "scalarized.value");
    return cast && anvil_instr_reserve_operands(cast, 1) && made(ctx, rewrite, ANVIL_OP_STORE, anvil_type_void(ctx), cast->result, allocation, NULL);
}

/* Bits a slice takes in a wide access's integer, from its least
 * significant one. */
static int64_t slice_shift(const aggregate_plan_t *plan, const aggregate_range_t *wide, const aggregate_range_t *slice)
{
    size_t at = slice->offset - wide->offset;
    return (int64_t)(8 * (plan->big_endian ? wide->size - at - slice->size : at));
}

/* `value` shifted by `shift` bits (none: `value`), NULL on failure. */
static anvil_value_t *shifted(anvil_ctx_t *ctx, aggregate_rewrite_t *rewrite, anvil_op_t op, anvil_type_t *integer, anvil_value_t *value, int64_t shift)
{
    if (!value || !shift)
        return value;
    anvil_value_t *amount = anvil_opt_make_const_int(ctx, integer, shift);
    anvil_instr_t *placed = amount ? made(ctx, rewrite, op, integer, value, amount, "scalarized.bits") : NULL;
    return placed ? placed->result : NULL;
}

static bool prepare_wide(anvil_ctx_t *ctx, const aggregate_plan_t *plan, aggregate_rewrite_t *rewrite, const aggregate_range_t *wide)
{
    anvil_instr_t *access = rewrite->access;
    anvil_type_t *integer = anvil_type_int_of_width(ctx, (unsigned)(8 * wide->size), false);
    if (!integer)
        return false;

    if (access->op == ANVIL_OP_LOAD)
    {
        anvil_value_t *bits = NULL;
        for (size_t index = 0; index < plan->range_count; index++)
        {
            const aggregate_range_t *slice = &plan->ranges[index];
            if (!slice->slice || !range_inside(slice, wide))
                continue;
            anvil_type_t *narrow = anvil_type_int_of_width(ctx, (unsigned)(8 * slice->size), false);
            anvil_instr_t *load = narrow ? made(ctx, rewrite, ANVIL_OP_LOAD, slice->type, slice->allocation->result, NULL, "scalarized.load") : NULL;
            anvil_value_t *value = load ? load->result : NULL;
            if (value && !anvil_type_is_integer(slice->type))
            {
                anvil_instr_t *cast = made(ctx, rewrite, integer_conversion(slice->type, true), narrow, value, NULL, "scalarized.bits");
                value = cast ? cast->result : NULL;
            }
            anvil_instr_t *wider = value ? made(ctx, rewrite, ANVIL_OP_ZEXT, integer, value, NULL, "scalarized.bits") : NULL;
            value = wider ? wider->result : NULL;
            value = shifted(ctx, rewrite, ANVIL_OP_SHL, integer, value, slice_shift(plan, wide, slice));
            if (value && bits)
            {
                anvil_instr_t *joined = made(ctx, rewrite, ANVIL_OP_OR, integer, bits, value, "scalarized.bits");
                value = joined ? joined->result : NULL;
            }
            if (!value)
                return false;
            bits = value;
        }
        if (!bits && !(bits = anvil_opt_make_const_int(ctx, integer, 0)))
            return false;
        anvil_instr_t *result = made(ctx, rewrite, integer_conversion(access->result->type, false), access->result->type, bits, NULL, "scalarized.value");
        rewrite->value = result ? result->result : NULL;
        return result != NULL;
    }

    anvil_type_t *stored = access->operands[0]->type;
    anvil_instr_t *bits = made(ctx, rewrite, integer_conversion(stored, true), integer, NULL, NULL, "scalarized.bits");
    if (!bits || !anvil_instr_reserve_operands(bits, 1))
        return false;
    for (size_t index = 0; index < plan->range_count; index++)
    {
        const aggregate_range_t *slice = &plan->ranges[index];
        if (!slice->slice || !range_inside(slice, wide))
            continue;
        anvil_value_t *value = shifted(ctx, rewrite, ANVIL_OP_SHR, integer, bits->result, slice_shift(plan, wide, slice));
        anvil_type_t *narrow = anvil_type_is_integer(slice->type) ? slice->type : anvil_type_int_of_width(ctx, (unsigned)(8 * slice->size), false);
        anvil_instr_t *part = value && narrow ? made(ctx, rewrite, ANVIL_OP_TRUNC, narrow, value, NULL, "scalarized.bits") : NULL;
        value = part ? part->result : NULL;
        if (value && !anvil_type_is_integer(slice->type))
        {
            anvil_instr_t *cast = made(ctx, rewrite, integer_conversion(slice->type, false), slice->type, value, NULL, "scalarized.value");
            value = cast ? cast->result : NULL;
        }
        if (!value || !made(ctx, rewrite, ANVIL_OP_STORE, anvil_type_void(ctx), value, slice->allocation->result, NULL))
            return false;
    }
    return true;
}

static bool prepare_slices(anvil_func_t *func, aggregate_plan_t *plan)
{
    anvil_ctx_t *ctx = func->parent->ctx;
    for (size_t index = 0; index < plan->range_count; index++)
    {
        aggregate_range_t *range = &plan->ranges[index];
        if (!range->slice)
            continue;
        anvil_type_t *pointer = anvil_type_ptr(ctx, range->type);
        if (!pointer)
            return false;

        range->allocation = anvil_instr_create(ctx, ANVIL_OP_ALLOCA, pointer, "scalarized");
        if (!range->allocation)
            return false;
    }

    /* The accesses of another type than their slice's and the wide ones. */
    for (size_t index = 0; index < plan->address_count; index++)
    {
        aggregate_address_t *address = &plan->addresses[index];
        if (address->range == SIZE_MAX)
            continue;
        const aggregate_range_t *range = &plan->ranges[address->range];
        if (range->slice && anvil_types_equal(range->type, address->pointer->type->data.pointee))
            continue;
        size_t slices = 0;
        for (size_t other = 0; other < plan->range_count; other++)
            slices += plan->ranges[other].slice && range_inside(&plan->ranges[other], range);
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            {
                bool load = instr->op == ANVIL_OP_LOAD && instr->operands[0] == address->pointer;
                bool store = instr->op == ANVIL_OP_STORE && instr->num_operands == 2 && instr->operands[1] == address->pointer;
                if (!load && !store)
                    continue;
                if (plan->rewrite_count == plan->capacity)
                    return false;
                aggregate_rewrite_t *rewrite = &plan->rewrites[plan->rewrite_count++];
                *rewrite = (aggregate_rewrite_t){ .access = instr };
                rewrite->made = anvil_ctx_calloc(ctx, WIDE_PER_SLICE * slices + WIDE_EXTRA, sizeof(*rewrite->made));
                if (!rewrite->made || !(range->slice ? prepare_conversion(ctx, rewrite, range) : prepare_wide(ctx, plan, rewrite, range)))
                    return false;
            }
    }
    return true;
}

static void apply_slices(anvil_opt_uses_t *uses, anvil_instr_t *allocation, aggregate_plan_t *plan)
{
    for (size_t index = 0; index < plan->range_count; index++)
        if (plan->ranges[index].allocation)
            anvil_opt_insert_before(allocation, plan->ranges[index].allocation);

    /* The rewritten accesses go.  A store's value is read when applied: it
     * may be a rewritten load, replaced by then. */
    for (size_t index = 0; index < plan->rewrite_count; index++)
    {
        aggregate_rewrite_t *rewrite = &plan->rewrites[index];
        anvil_instr_t *access = rewrite->access;
        if (access->op == ANVIL_OP_STORE)
            rewrite->made[0]->operands[rewrite->made[0]->num_operands++] = access->operands[0];
        for (size_t made_index = 0; made_index < rewrite->count; made_index++)
        {
            anvil_opt_insert_before(access, rewrite->made[made_index]);
            anvil_opt_uses_add_reader(uses, rewrite->made[made_index]);
        }
        if (access->op == ANVIL_OP_LOAD)
            anvil_opt_uses_replace(uses, access->result, rewrite->value);
        anvil_opt_erase_instr(access);
    }

    /* Rewrite scalar addresses before unlinking the entire derived-address
     * tree. No allocation or fallible operation remains after this point. */
    for (size_t index = 0; index < plan->address_count; index++)
    {
        aggregate_address_t *address = &plan->addresses[index];
        if (address->range != SIZE_MAX && plan->ranges[address->range].slice)
            anvil_opt_uses_replace(uses, address->pointer, plan->ranges[address->range].allocation->result);
    }

    for (size_t index = plan->address_count; index > 0; index--)
        anvil_opt_erase_instr(plan->addresses[index - 1].pointer->data.instr);
}

static void free_plan(aggregate_plan_t *plan)
{
    for (size_t index = 0; index < plan->rewrite_count; index++)
        free(plan->rewrites[index].made);
    free(plan->addresses);
    free(plan->ranges);
    free(plan->rewrites);
}

anvil_pass_result_t anvil_pass_sroa(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->entry)
        return ANVIL_PASS_RUN_UNCHANGED;

    size_t capacity = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
    {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
        {
            if (capacity == SIZE_MAX)
            {
                anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Aggregate analysis size overflow");
                return ANVIL_PASS_RUN_ERROR;
            }

            capacity++;
        }
    }

    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    anvil_opt_uses_t uses;
    anvil_opt_uses_build(&uses, func);
    for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
    {
        if (instr->op != ANVIL_OP_ALLOCA || instr->num_operands)
            continue;

        anvil_type_t *type = instr->result->type->data.pointee;
        if (type->kind != ANVIL_TYPE_STRUCT && type->kind != ANVIL_TYPE_ARRAY)
            continue;

        aggregate_plan_t plan = { .capacity = capacity, .object_size = type->size, .big_endian = arch && arch->endian == ANVIL_ENDIAN_BIG };
        plan.addresses = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.addresses));
        plan.ranges = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.ranges));
        plan.rewrites = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.rewrites));
        if (!plan.addresses || !plan.ranges || !plan.rewrites)
        {
            free_plan(&plan);
            anvil_opt_uses_destroy(&uses);
            return ANVIL_PASS_RUN_ERROR;
        }

        plan.addresses[plan.address_count++] = (aggregate_address_t){ .pointer = instr->result, .range = SIZE_MAX };
        bool eligible = true;
        for (size_t index = 0; eligible && index < plan.address_count; index++)
            eligible = collect_address_users(func, &uses, &plan, index);

        if (eligible && partition_ranges(&plan))
        {
            if (integer_slices(ctx, arch, &plan) && prepare_slices(func, &plan))
            {
                apply_slices(&uses, instr, &plan);
                result = ANVIL_PASS_RUN_CHANGED;
            }
            else
            {
                result = ANVIL_PASS_RUN_ERROR;
            }
        }

        free_plan(&plan);
        if (result == ANVIL_PASS_RUN_ERROR)
            break;
    }

    anvil_opt_uses_destroy(&uses);
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return result;
}
