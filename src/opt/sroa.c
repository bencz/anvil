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
 * slice holds as zero.
 *
 * A block copy, move or fill of a constant size between the aggregate and
 * other memory becomes the loads and stores of the slices inside its range
 * (a slice it overlaps must lie inside it), at the matching offsets of the
 * other pointer; a fill stores its byte replicated.  The bytes of such a
 * range no access reaches become integer slices where a block operation
 * writes them; a copy out of the aggregate skips the bytes none writes
 * (they are uninitialized).  A copy onto itself goes.  A scalar allocation
 * a block operation touches splits the same way, for mem2reg.  A compare, a
 * volatile operation, one of a variable size, one between two places of the
 * aggregate or one of more slices than the lowering makes accesses keeps it
 * in memory. */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* A block memory operation on the aggregate, at `offset` for `size` bytes
 * (its destination's when `writes`).  `self`: a copy or move onto itself. */
typedef struct {
    anvil_instr_t *op;
    size_t offset;
    size_t size;
    bool writes;
    bool self;
} aggregate_block_t;

typedef struct {
    aggregate_address_t *addresses;
    aggregate_range_t *ranges;
    aggregate_rewrite_t *rewrites;
    aggregate_block_t *blocks;
    size_t address_count;
    size_t range_count;
    size_t rewrite_count;
    size_t block_count;
    size_t capacity;
    size_t object_size;
    bool big_endian;
} aggregate_plan_t;

/* Instructions a wide access makes per slice (a load: load, conversion,
 * extension, shift, or; a store: shift, truncation, conversion, store) and
 * besides them (the value's or the result's conversion). */
enum { WIDE_PER_SLICE = 5, WIDE_EXTRA = 1 };

/* The instructions a block operation makes per slice, a copy's being the
 * most: the other pointer's address (anvil_opt_offset_address), the load
 * and the store (a fill: the byte extended, replicated, converted, and the
 * store). */
enum { BLOCK_PER_SLICE = ANVIL_OPT_OFFSET_ADDRESS_INSTRS + 2 };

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

/* Block operation `instr` reaching the aggregate through `address` as its
 * `operand`: its range recorded, or its copy onto itself marked. */
static bool register_block(aggregate_plan_t *plan, const aggregate_address_t *address, anvil_instr_t *instr, size_t operand)
{
    const anvil_value_t *pointer;
    size_t size;
    if (instr->op == ANVIL_OP_MEM_COMPARE || instr->memory_access.is_volatile || !anvil_memory_block_range(instr, operand, &pointer, &size) ||
        size == ANVIL_MEMORY_SIZE_UNKNOWN || address->offset > plan->object_size || size > plan->object_size - address->offset)
        return false;

    for (size_t index = 0; index < plan->block_count; index++)
    {
        aggregate_block_t *block = &plan->blocks[index];
        if (block->op != instr)
            continue;
        if (block->offset != address->offset)
            return false;
        block->self = true;
        return true;
    }

    if (plan->block_count == plan->capacity)
        return false;
    plan->blocks[plan->block_count++] = (aggregate_block_t){ .op = instr, .offset = address->offset, .size = size, .writes = operand == ANVIL_MEM_OPERAND_DST };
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
        else if (anvil_op_is_mem(instr->op) && operand != ANVIL_MEM_OPERAND_SIZE)
        {
            if (!register_block(plan, address, instr, operand))
                return false;
        }
        else
        {
            /* Address identity, escapes and reinterpretation may
             * observe layout or aliasing that splitting would change. */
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

/* Where floating registers need not keep every bit pattern
 * (anvil_ctx_float_copies_exact), a floating slice that a store
 * of another type writes (an integer or a pointer of its size, or a wider
 * access over it) holds its bytes as an integer. */
static bool integer_slices(anvil_ctx_t *ctx, const anvil_arch_info_t *arch, aggregate_plan_t *plan)
{
    if (!arch || anvil_ctx_float_copies_exact(ctx, arch))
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

/* The slice holding byte `at`, SIZE_MAX for none. */
static size_t slice_at(const aggregate_plan_t *plan, size_t at)
{
    for (size_t index = 0; index < plan->range_count; index++)
    {
        const aggregate_range_t *range = &plan->ranges[index];
        if (range->slice && range->offset <= at && at - range->offset < range->size)
            return index;
    }
    return SIZE_MAX;
}

/* Where the bytes from `at` (no slice's) stop being alike: the first start
 * or end of a range or of a block operation's range past `at`, `end` at
 * most.  A slice made there lies inside or outside each of them. */
static size_t gap_end(const aggregate_plan_t *plan, size_t at, size_t end)
{
    size_t stop = end;
    for (size_t index = 0; index < plan->range_count + plan->block_count; index++)
    {
        bool range = index < plan->range_count;
        const aggregate_block_t *block = range ? NULL : &plan->blocks[index - plan->range_count];
        if (block && block->self)
            continue;
        size_t first = range ? plan->ranges[index].offset : block->offset;
        size_t last = first + (range ? plan->ranges[index].size : block->size);
        if (first > at && first < stop)
            stop = first;
        if (last > at && last < stop)
            stop = last;
    }
    return stop;
}

/* Whether a block operation writes byte `at` of the aggregate. */
static bool block_written(const aggregate_plan_t *plan, size_t at)
{
    for (size_t index = 0; index < plan->block_count; index++)
    {
        const aggregate_block_t *block = &plan->blocks[index];
        if (block->writes && !block->self && block->offset <= at && at - block->offset < block->size)
            return true;
    }
    return false;
}

/* The slices of the block operations' ranges: each slice one overlaps lies
 * inside it and holds no boolean (else `*fits` is false), and its bytes
 * move as bits; the bytes no slice holds that a block operation writes get
 * integer slices, `word` wide at most and aligned to their size.  At most
 * ANVIL_OPT_MEM_STRAIGHT_ACCESSES slices per operation.  False only on a failed
 * allocation. */
static bool cover_blocks(anvil_ctx_t *ctx, const anvil_arch_info_t *arch, aggregate_plan_t *plan, bool *fits)
{
    *fits = !plan->block_count || arch;
    size_t room = plan->capacity;
    size_t word = arch ? anvil_opt_mem_scalar_bytes(arch) : 0;
    for (size_t index = 0; *fits && index < plan->block_count; index++)
    {
        const aggregate_block_t *block = &plan->blocks[index];
        size_t slices = 0, end = block->offset + block->size;
        for (size_t at = block->offset; !block->self && *fits && at < end;)
        {
            size_t found = slice_at(plan, at);
            if (found != SIZE_MAX)
            {
                aggregate_range_t *slice = &plan->ranges[found];
                *fits = slice->offset >= block->offset && slice->offset + slice->size <= end && slice->type->kind != ANVIL_TYPE_I1 &&
                        ++slices <= ANVIL_OPT_MEM_STRAIGHT_ACCESSES;
                slice->bits_stored = true;
                at = slice->offset + slice->size;
                continue;
            }
            size_t stop = gap_end(plan, at, end);
            if (!block_written(plan, at))
            {
                at = stop;
                continue;
            }
            size_t width = word;
            while (width > 1 && (at % width || width > stop - at))
                width /= 2;
            if (plan->range_count == room)
            {
                if (room > SIZE_MAX / 2 / sizeof(*plan->ranges))
                    return false;
                aggregate_range_t *grown = anvil_ctx_realloc(ctx, plan->ranges, 2 * room * sizeof(*plan->ranges));
                if (!grown)
                    return false;
                plan->ranges = grown;
                room *= 2;
            }
            anvil_type_t *type = anvil_type_int_of_width(ctx, (unsigned)(8 * width), false);
            if (!type)
                return false;
            plan->ranges[plan->range_count++] =
                (aggregate_range_t){ .offset = at, .size = width, .type = type, .slice = true, .stored = true, .bits_stored = true };
            *fits = ++slices <= ANVIL_OPT_MEM_STRAIGHT_ACCESSES;
            at += width;
        }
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

/* One slice of a block operation: a fill's byte replicated and stored in
 * it, or its bytes loaded from or stored to the other pointer. */
static bool prepare_block_slice(anvil_ctx_t *ctx, const aggregate_block_t *block, aggregate_rewrite_t *rewrite, const aggregate_range_t *slice)
{
    anvil_instr_t *op = block->op;
    anvil_value_t *allocation = slice->allocation->result;
    anvil_type_t *store_type = anvil_type_void(ctx);
    if (op->op == ANVIL_OP_MEM_FILL)
    {
        anvil_value_t *byte = op->operands[ANVIL_MEM_OPERAND_SRC], *bits = byte;
        anvil_type_t *integer = anvil_type_int_of_width(ctx, (unsigned)(8 * slice->size), false);
        if (!integer)
            return false;
        if (anvil_opt_is_const_int(byte))
        {
            bits = anvil_opt_make_const_int(ctx, integer, (int64_t)anvil_opt_replicated_byte((uint8_t)anvil_const_int_bits(byte), (unsigned)slice->size));
        }
        else if (slice->size > 1)
        {
            anvil_instr_t *wide = made(ctx, rewrite, ANVIL_OP_ZEXT, integer, byte, NULL, "scalarized.bits");
            anvil_value_t *ones = anvil_opt_make_const_int(ctx, integer, (int64_t)anvil_opt_replicated_byte(1, (unsigned)slice->size));
            anvil_instr_t *spread = wide && ones ? made(ctx, rewrite, ANVIL_OP_MUL, integer, wide->result, ones, "scalarized.bits") : NULL;
            bits = spread ? spread->result : NULL;
        }
        if (bits && !anvil_types_equal(bits->type, slice->type))
        {
            anvil_instr_t *cast = made(ctx, rewrite, scalar_conversion(bits->type, slice->type), slice->type, bits, NULL, "scalarized.value");
            bits = cast ? cast->result : NULL;
        }
        return bits && made(ctx, rewrite, ANVIL_OP_STORE, store_type, bits, allocation, NULL);
    }

    size_t offset = slice->offset - block->offset;
    if (block->writes)
    {
        anvil_instr_t *source = anvil_opt_offset_address(ctx, op->operands[ANVIL_MEM_OPERAND_SRC], offset, slice->type, rewrite->made, &rewrite->count);
        anvil_instr_t *load = source ? made(ctx, rewrite, ANVIL_OP_LOAD, slice->type, source->result, NULL, "scalarized.load") : NULL;
        return load && made(ctx, rewrite, ANVIL_OP_STORE, store_type, load->result, allocation, NULL);
    }
    anvil_instr_t *load = made(ctx, rewrite, ANVIL_OP_LOAD, slice->type, allocation, NULL, "scalarized.load");
    anvil_instr_t *target = load ? anvil_opt_offset_address(ctx, op->operands[ANVIL_MEM_OPERAND_DST], offset, slice->type, rewrite->made, &rewrite->count) : NULL;
    return target && made(ctx, rewrite, ANVIL_OP_STORE, store_type, load->result, target->result, NULL);
}

/* Each block operation's rewrite: its slices' loads and stores in offset
 * order (a copy onto itself: none). */
static bool prepare_blocks(anvil_ctx_t *ctx, aggregate_plan_t *plan)
{
    for (size_t index = 0; index < plan->block_count; index++)
    {
        const aggregate_block_t *block = &plan->blocks[index];
        if (plan->rewrite_count == plan->capacity)
            return false;
        aggregate_rewrite_t *rewrite = &plan->rewrites[plan->rewrite_count++];
        *rewrite = (aggregate_rewrite_t){ .access = block->op };
        size_t slices = 0, end = block->offset + block->size;
        for (size_t other = 0; !block->self && other < plan->range_count; other++)
            slices += plan->ranges[other].slice && plan->ranges[other].offset >= block->offset && plan->ranges[other].offset < end;
        if (slices && !(rewrite->made = anvil_ctx_calloc(ctx, BLOCK_PER_SLICE * slices, sizeof(*rewrite->made))))
            return false;
        for (size_t at = block->offset; slices && at < end;)
        {
            size_t found = slice_at(plan, at);
            if (found == SIZE_MAX)
            {
                at = gap_end(plan, at, end);
                continue;
            }
            if (!prepare_block_slice(ctx, block, rewrite, &plan->ranges[found]))
                return false;
            at = plan->ranges[found].offset + plan->ranges[found].size;
        }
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

    /* The block operations' rewrites go first: an operation may read a load
     * another rewrite replaces, whose new value then reaches its copies. */
    if (!prepare_blocks(ctx, plan))
        return false;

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
    free(plan->blocks);
}

/* The roots (anvil_memory_offset) of the block operations' pointers, into
 * `*roots` (NULL for none). */
static bool block_roots(anvil_ctx_t *ctx, anvil_func_t *func, const anvil_value_t ***roots, size_t *count)
{
    size_t capacity = 0;
    *roots = NULL;
    *count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            capacity += anvil_op_is_mem(instr->op) ? ANVIL_MEM_OPERAND_SRC - ANVIL_MEM_OPERAND_DST + 1 : 0;
    if (!capacity)
        return true;
    *roots = anvil_ctx_calloc(ctx, capacity, sizeof(**roots));
    if (!*roots)
        return false;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            for (size_t operand = ANVIL_MEM_OPERAND_DST; anvil_op_is_mem(instr->op) && operand <= ANVIL_MEM_OPERAND_SRC; operand++)
            {
                const anvil_value_t *pointer, *root;
                size_t size;
                int64_t offset;
                if (anvil_memory_block_range(instr, operand, &pointer, &size) && anvil_memory_offset(pointer, &root, &offset))
                    (*roots)[(*count)++] = root;
            }
    return true;
}

static bool block_root(const anvil_value_t *const *roots, size_t count, const anvil_value_t *value)
{
    for (size_t index = 0; index < count; index++)
        if (roots[index] == value)
            return true;
    return false;
}

/* The function's instructions: a bound of every list of a plan. */
static bool instruction_count(anvil_func_t *func, size_t *count)
{
    *count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
        {
            if (*count == SIZE_MAX)
            {
                anvil_set_error(func->parent->ctx, ANVIL_ERR_NOMEM, "Aggregate analysis size overflow");
                return false;
            }
            (*count)++;
        }
    return true;
}

/* Local tables.  An aggregate allocation whose address does not escape
 * (each address based on it is the source of address arithmetic, a
 * compare's operand, or the address of a load, of a store of a constant or
 * of a fill of a constant byte and size), whose stores and fills write
 * whole scalars at constant offsets, and whose loads each read scalars that
 * hold one constant on every path to the load, the same at every load,
 * becomes an internal read-only global holding those constants: its stores
 * and fills go and its loads read the global.  Its contents are then the
 * same in every activation of the function, and as nothing outside the
 * function sees its address, no activation can tell its address from
 * another's (C requires distinct objects only where a program can see them
 * at once). */
enum {
    TABLE_BYTE_LIMIT = 4096,
    TABLE_LEAF_LIMIT = 512,
    /* Blocks times leaves: the dataflow's state at block starts and ends. */
    TABLE_STATE_LIMIT = 1 << 18,
};

/* A leaf's state at a point: no path reaches it yet (TABLE_UNSEEN),
 * nothing was stored there on some path (TABLE_UNSET), the paths left
 * different constants (TABLE_MIXED), or TABLE_VALUE + the index of the one
 * constant every path left. */
enum { TABLE_UNSEEN, TABLE_UNSET, TABLE_MIXED, TABLE_VALUE };

typedef struct {
    size_t offset;
    anvil_type_t *type;
} table_leaf_t;

typedef struct {
    anvil_ctx_t *ctx;
    const anvil_value_t *object;
    size_t size;
    table_leaf_t leaves[TABLE_LEAF_LIMIT];
    size_t leaf_count;
    anvil_value_t **values; /* the distinct constants, by value index */
    size_t value_count;
    size_t value_capacity;
    uint32_t *final;        /* per leaf: the constant every load reads there, or TABLE_UNSEEN */
    anvil_opt_cfg_t cfg;
    uint32_t *in;           /* per block, per leaf: the state at its start */
    uint32_t *out;          /* and at its end */
    uint32_t *scratch;
} table_plan_t;

/* The scalar leaves of `type` at `offset` on, in address order; false for
 * a union, a vector, a boolean, or past the limit. */
static bool table_leaves(table_plan_t *plan, anvil_type_t *type, size_t offset)
{
    switch (type->kind) {
    case ANVIL_TYPE_ARRAY: {
        anvil_type_t *element = type->data.array.elem;
        if (!element || !element->size)
            return false;
        for (size_t index = 0; index < type->data.array.count; index++)
            if (!table_leaves(plan, element, offset + index * element->size))
                return false;
        return true;
    }
    case ANVIL_TYPE_STRUCT:
        if (type->data.struc.is_union)
            return false;
        for (size_t field = 0; field < type->data.struc.num_fields; field++)
            if (!table_leaves(plan, type->data.struc.fields[field], offset + type->data.struc.offsets[field]))
                return false;
        return true;
    default:
        if (!type->size || plan->leaf_count == TABLE_LEAF_LIMIT || type->kind == ANVIL_TYPE_I1 ||
            (!anvil_type_is_integer(type) && !anvil_type_is_floating(type) && type->kind != ANVIL_TYPE_PTR))
            return false;
        plan->leaves[plan->leaf_count++] = (table_leaf_t){ offset, type };
        return true;
    }
}

/* The first leaf ending past `offset`. */
static size_t table_first_leaf(const table_plan_t *plan, size_t offset)
{
    size_t low = 0, high = plan->leaf_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (plan->leaves[middle].offset + plan->leaves[middle].type->size <= offset)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

/* Whether two constants of one leaf type are one value: an integer's bits,
 * a floating point number's (a zero's sign included), a null pointer, or
 * one address constant. */
static bool table_same_constant(const anvil_value_t *left, const anvil_value_t *right)
{
    if (left->kind != right->kind || !anvil_types_equal(left->type, right->type))
        return false;
    if (left->kind == ANVIL_VAL_CONST_INT)
        return anvil_const_int_bits(left) == anvil_const_int_bits(right);
    if (left->kind == ANVIL_VAL_CONST_FLOAT)
        return memcmp(&left->data.f, &right->data.f, sizeof(left->data.f)) == 0;
    return left->kind == ANVIL_VAL_CONST_NULL || left == right;
}

/* The state of a leaf holding `constant` (of the leaf's type); 0 when
 * there is none or the table cannot grow. */
static uint32_t table_value(table_plan_t *plan, anvil_value_t *constant)
{
    if (!constant)
        return 0;
    for (size_t index = 0; index < plan->value_count; index++)
        if (table_same_constant(plan->values[index], constant))
            return TABLE_VALUE + (uint32_t)index;
    if (plan->value_count == plan->value_capacity) {
        size_t capacity = plan->value_capacity ? plan->value_capacity * 2 : 16;
        anvil_value_t **grown = anvil_ctx_realloc(plan->ctx, plan->values, capacity * sizeof(*grown));
        if (!grown)
            return 0;
        plan->values = grown;
        plan->value_capacity = capacity;
    }
    plan->values[plan->value_count] = constant;
    return TABLE_VALUE + (uint32_t)plan->value_count++;
}

/* `value`, stored whole into `leaf`, as a constant for it: an integer of
 * its size (of the leaf's type), a floating point constant, a null pointer
 * or a string of its type, or an address constant for a pointer leaf (cast
 * to its type by table_initializer); NULL for anything else. */
static anvil_value_t *table_stored_constant(table_plan_t *plan, const table_leaf_t *leaf, anvil_value_t *value)
{
    anvil_type_t *type = leaf->type;
    if (!value->type || value->type->size != type->size)
        return NULL;
    if (value->kind == ANVIL_VAL_CONST_INT && anvil_type_is_integer(type) && anvil_type_is_integer(value->type))
        return anvil_opt_make_const_int(plan->ctx, type, (int64_t)anvil_const_int_bits(value));
    if ((value->kind == ANVIL_VAL_CONST_FLOAT || value->kind == ANVIL_VAL_CONST_NULL || value->kind == ANVIL_VAL_CONST_STRING) &&
        anvil_types_equal(value->type, type))
        return value;
    if ((value->kind == ANVIL_VAL_CONST_SYMBOL_ADDR || value->kind == ANVIL_VAL_CONST_GEP) && type->kind == ANVIL_TYPE_PTR &&
        value->type->kind == ANVIL_TYPE_PTR)
        return value;
    return NULL;
}

/* Whether `pointer` is based on the object. */
static bool table_address(const table_plan_t *plan, const anvil_value_t *pointer)
{
    return pointer && pointer->type && pointer->type->kind == ANVIL_TYPE_PTR && anvil_memory_root(pointer) == plan->object;
}

/* The leaves [*first, *last) a store or a fill of the object writes at a
 * constant offset: every leaf with a byte in the range lies wholly in it
 * (a fill may cover padding too); false otherwise. */
static bool table_written_leaves(const table_plan_t *plan, const anvil_value_t *pointer, size_t size, size_t *first, size_t *last)
{
    anvil_memory_address_t address;
    if (!anvil_memory_indexed_offset(pointer, &address) || address.root != plan->object || address.index || address.offset < 0 ||
        size == ANVIL_MEMORY_SIZE_UNKNOWN || !size || (uint64_t)address.offset > plan->size || size > plan->size - (size_t)address.offset)
        return false;
    size_t start = (size_t)address.offset, end = start + size;
    *first = table_first_leaf(plan, start);
    size_t leaf = *first;
    for (; leaf < plan->leaf_count && plan->leaves[leaf].offset < end; leaf++)
        if (plan->leaves[leaf].offset < start || plan->leaves[leaf].offset + plan->leaves[leaf].type->size > end)
            return false;
    *last = leaf;
    return true;
}

/* Applies `instr` to the leaf states `state`: a store of a constant or a
 * fill of the object writes its leaves (each the fill's byte replicated; a
 * floating or a pointer leaf only of zeros).  False when `instr` writes the
 * object otherwise, or a constant cannot be recorded. */
static bool table_apply(table_plan_t *plan, const anvil_instr_t *instr, uint32_t *state)
{
    size_t first, last;
    if (instr->op == ANVIL_OP_STORE && instr->num_operands == 2 && table_address(plan, instr->operands[1])) {
        anvil_value_t *value = instr->operands[0];
        if (instr->memory_access.is_volatile || !table_written_leaves(plan, instr->operands[1], value->type->size, &first, &last) || last != first + 1 ||
            plan->leaves[first].type->size != value->type->size)
            return false;
        uint32_t constant = table_value(plan, table_stored_constant(plan, &plan->leaves[first], value));
        state[first] = constant;
        return constant != 0;
    }
    const anvil_value_t *destination;
    size_t size;
    if (instr->op != ANVIL_OP_MEM_FILL || !anvil_memory_block_range(instr, ANVIL_MEM_OPERAND_DST, &destination, &size) || !table_address(plan, destination))
        return true;
    const anvil_value_t *byte = instr->operands[1];
    if (instr->memory_access.is_volatile || byte->kind != ANVIL_VAL_CONST_INT || !table_written_leaves(plan, destination, size, &first, &last))
        return false;
    uint8_t filled = (uint8_t)anvil_const_int_bits(byte);
    for (size_t leaf = first; leaf < last; leaf++) {
        anvil_type_t *type = plan->leaves[leaf].type;
        if (filled && !anvil_type_is_integer(type))
            return false;
        anvil_value_t *constant = anvil_type_is_integer(type) ? anvil_opt_make_const_int(plan->ctx, type, (int64_t)anvil_opt_replicated_byte(filled, (unsigned)type->size))
                                                              : anvil_const_zero(plan->ctx, type);
        if (!(state[leaf] = table_value(plan, constant)))
            return false;
    }
    return true;
}

/* Whether the leaves holding bytes [start, end) are known constants in
 * `state` (or the load never runs: unseen), with no byte outside a leaf,
 * each the one every load reads there. */
static bool table_reads_range(table_plan_t *plan, const uint32_t *state, size_t start, size_t end)
{
    size_t covered = start;
    for (size_t leaf = table_first_leaf(plan, start); covered < end; leaf++) {
        if (leaf == plan->leaf_count || plan->leaves[leaf].offset > covered)
            return false;
        uint32_t held = state[leaf];
        if (held == TABLE_UNSET || held == TABLE_MIXED || (held >= TABLE_VALUE && plan->final[leaf] != TABLE_UNSEEN && plan->final[leaf] != held))
            return false;
        if (held >= TABLE_VALUE)
            plan->final[leaf] = held;
        covered = plan->leaves[leaf].offset + plan->leaves[leaf].type->size;
    }
    return true;
}

/* Whether load `instr` of the object reads known constants (table_reads_range): at its constant offset, at each offset
 * its one variable index may give inside the object, or anywhere in it. */
static bool table_load(table_plan_t *plan, const anvil_instr_t *instr, const uint32_t *state)
{
    size_t size = instr->result->type->size;
    anvil_memory_address_t address;
    if (instr->memory_access.is_volatile || !size || size > plan->size)
        return false;
    if (!anvil_memory_indexed_offset(instr->operands[0], &address) || address.root != plan->object)
        return table_reads_range(plan, state, 0, plan->size);
    if (!address.index) {
        if (address.offset < 0 || (uint64_t)address.offset > plan->size - size)
            return false;
        return table_reads_range(plan, state, (size_t)address.offset, (size_t)address.offset + size);
    }
    /* offset + k * scale for every k that keeps the load inside the object (another k leaves it). */
    int64_t scale = (int64_t)address.scale, offset = address.offset % scale;
    if (offset < 0)
        offset += scale;
    for (int64_t at = offset; (uint64_t)at + size <= plan->size; at += scale)
        if (!table_reads_range(plan, state, (size_t)at, (size_t)at + size))
            return false;
    return true;
}

/* Runs the leaf states to their fixed point over the blocks, then checks every load; false when an access does not
 * fit, when no load reads the object (nothing to fold), or when a constant cannot be recorded (the context's error then
 * says so). */
static bool table_dataflow(table_plan_t *plan)
{
    const anvil_opt_cfg_t *cfg = &plan->cfg;
    size_t leaves = plan->leaf_count;
    for (size_t leaf = 0; leaf < leaves; leaf++)
        plan->in[cfg->entry * leaves + leaf] = TABLE_UNSET;
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t rank = 0; rank < cfg->reachable_count; rank++) {
            size_t block = cfg->rpo[rank];
            uint32_t *in = &plan->in[block * leaves];
            if (block != cfg->entry)
                for (size_t leaf = 0; leaf < leaves; leaf++)
                    in[leaf] = TABLE_UNSEEN;
            for (size_t edge = cfg->predecessor_offsets[block]; block != cfg->entry && edge < cfg->predecessor_offsets[block + 1]; edge++) {
                const uint32_t *from = &plan->out[cfg->predecessors[edge] * leaves];
                for (size_t leaf = 0; leaf < leaves; leaf++)
                    in[leaf] = from[leaf] == TABLE_UNSEEN || from[leaf] == in[leaf] ? in[leaf] : in[leaf] == TABLE_UNSEEN ? from[leaf] : TABLE_MIXED;
            }
            memcpy(plan->scratch, in, leaves * sizeof(*plan->scratch));
            for (const anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next)
                if (!table_apply(plan, instr, plan->scratch))
                    return false;
            uint32_t *out = &plan->out[block * leaves];
            if (memcmp(out, plan->scratch, leaves * sizeof(*out)) != 0) {
                memcpy(out, plan->scratch, leaves * sizeof(*out));
                changed = true;
            }
        }
    }
    bool read = false;
    for (size_t rank = 0; rank < cfg->reachable_count; rank++) {
        size_t block = cfg->rpo[rank];
        memcpy(plan->scratch, &plan->in[block * leaves], leaves * sizeof(*plan->scratch));
        for (const anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next) {
            bool load = instr->op == ANVIL_OP_LOAD && table_address(plan, instr->operands[0]);
            if ((load && !table_load(plan, instr, plan->scratch)) || !table_apply(plan, instr, plan->scratch))
                return false;
            read |= load;
        }
    }
    return read;
}

/* The initializer of `type` at `offset` from the leaves' constants (a leaf no load reads: its zero); NULL on failure. */
static anvil_value_t *table_initializer(table_plan_t *plan, anvil_type_t *type, size_t offset, size_t *leaf)
{
    if (type->kind != ANVIL_TYPE_ARRAY && type->kind != ANVIL_TYPE_STRUCT) {
        uint32_t held = plan->final[*leaf];
        (*leaf)++;
        if (held < TABLE_VALUE)
            return anvil_const_zero(plan->ctx, type);
        anvil_value_t *constant = plan->values[held - TABLE_VALUE];
        bool address = constant->kind == ANVIL_VAL_CONST_SYMBOL_ADDR || constant->kind == ANVIL_VAL_CONST_GEP;
        return address ? anvil_const_ptr_cast(constant, type) : constant;
    }
    bool array = type->kind == ANVIL_TYPE_ARRAY;
    size_t count = array ? type->data.array.count : type->data.struc.num_fields;
    anvil_value_t **members = anvil_ctx_calloc(plan->ctx, count ? count : 1, sizeof(*members));
    bool built = members != NULL;
    for (size_t member = 0; built && member < count; member++) {
        anvil_type_t *member_type = array ? type->data.array.elem : type->data.struc.fields[member];
        size_t at = offset + (array ? member * member_type->size : type->data.struc.offsets[member]);
        built = (members[member] = table_initializer(plan, member_type, at, leaf)) != NULL;
    }
    anvil_value_t *init = !built ? NULL : array ? anvil_const_array(plan->ctx, type->data.array.elem, members, count)
                                                : anvil_const_struct(plan->ctx, type, members, count);
    free(members);
    return init;
}

static void table_destroy(table_plan_t *plan)
{
    free(plan->values);
    free(plan->final);
    free(plan->in);
    free(plan->out);
    free(plan->scratch);
    anvil_opt_cfg_destroy(&plan->cfg);
    free(plan);
}

/* Makes allocation `allocation` a local table where it is one (see above). */
static anvil_pass_result_t local_table(anvil_ctx_t *ctx, anvil_func_t *func, anvil_instr_t *allocation)
{
    anvil_type_t *type = allocation->result->type->data.pointee;
    size_t alignment = allocation->memory_access.alignment;
    if ((type->kind != ANVIL_TYPE_ARRAY && type->kind != ANVIL_TYPE_STRUCT) || !type->size || type->size > TABLE_BYTE_LIMIT ||
        alignment > anvil_ctx_max_global_alignment(ctx) || (alignment && !anvil_alignment_fits(alignment, type)))
        return ANVIL_PASS_RUN_UNCHANGED;
    table_plan_t *plan = anvil_ctx_calloc(ctx, 1, sizeof(*plan));
    if (!plan)
        return ANVIL_PASS_RUN_ERROR;
    plan->ctx = ctx;
    plan->object = allocation->result;
    plan->size = type->size;
    /* No merge, no block operation but a fill: every address based on the object has it as its root (table_address). */
    if (!table_leaves(plan, type, 0) || !anvil_memory_hidden_with(plan->object, 0)) {
        free(plan);
        return ANVIL_PASS_RUN_UNCHANGED;
    }
    if (!anvil_opt_cfg_build(func, &plan->cfg)) {
        free(plan);
        return ANVIL_PASS_RUN_ERROR;
    }
    size_t states = plan->cfg.count * plan->leaf_count;
    if (states > TABLE_STATE_LIMIT) {
        table_destroy(plan);
        return ANVIL_PASS_RUN_UNCHANGED;
    }
    plan->final = anvil_ctx_calloc(ctx, plan->leaf_count, sizeof(*plan->final));
    plan->in = anvil_ctx_calloc(ctx, states, sizeof(*plan->in));
    plan->out = anvil_ctx_calloc(ctx, states, sizeof(*plan->out));
    plan->scratch = anvil_ctx_calloc(ctx, plan->leaf_count, sizeof(*plan->scratch));
    if (!plan->final || !plan->in || !plan->out || !plan->scratch) {
        table_destroy(plan);
        return ANVIL_PASS_RUN_ERROR;
    }
    if (!table_dataflow(plan)) {
        table_destroy(plan);
        return anvil_ctx_get_last_error(ctx) == ANVIL_OK ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_ERROR;
    }

    /* Everything the rewrite needs, made before the IR changes. */
    size_t leaf = 0;
    anvil_value_t *init = table_initializer(plan, type, 0, &leaf);
    if (!init || !anvil_global_initializer_valid(func->parent, type, init)) {
        table_destroy(plan);
        return ANVIL_PASS_RUN_ERROR;
    }
    char name[160];
    snprintf(name, sizeof(name), "%s.%s", func->name ? func->name : "local", allocation->result->name ? allocation->result->name : "table");
    /* With the initializer and the alignment checked, only the address constant's allocation can fail once the global
     * exists; an internal global nothing names is still valid IR. */
    anvil_value_t *global = anvil_opt_add_internal_global(func->parent, name, type);
    anvil_value_t *address = global ? anvil_const_symbol_addr(global) : NULL;
    if (!address || !anvil_global_set_initializer(global, init) || !anvil_global_set_constant(global, true) ||
        (alignment && !anvil_global_set_alignment(global, alignment))) {
        table_destroy(plan);
        return ANVIL_PASS_RUN_ERROR;
    }
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first, *next; instr; instr = next) {
            next = instr->next;
            if ((instr->op == ANVIL_OP_STORE && table_address(plan, instr->operands[1])) ||
                (instr->op == ANVIL_OP_MEM_FILL && table_address(plan, instr->operands[ANVIL_MEM_OPERAND_DST])))
                anvil_opt_erase_instr(instr);
        }
    /* A global names its storage as an address operand, its address constant elsewhere.  The allocation, now unused,
     * stays for dead code elimination: the caller walks the entry block on from it. */
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands; operand++)
                if (instr->operands[operand] == allocation->result)
                    instr->operands[operand] = anvil_sem_operand_is_address(instr->op, operand) ? global : address;
    table_destroy(plan);
    return ANVIL_PASS_RUN_CHANGED;
}

anvil_pass_result_t anvil_pass_sroa(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->entry)
        return ANVIL_PASS_RUN_UNCHANGED;

    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    const anvil_value_t **roots;
    size_t root_count;
    if (!block_roots(ctx, func, &roots, &root_count))
        return ANVIL_PASS_RUN_ERROR;

    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    anvil_opt_uses_t uses;
    anvil_opt_uses_build(&uses, func);
    for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
    {
        if (instr->op != ANVIL_OP_ALLOCA || instr->num_operands)
            continue;

        /* A scalar one only where a block operation touches it: mem2reg
         * promotes the others. */
        anvil_type_t *type = instr->result->type->data.pointee;
        bool aggregate = type->kind == ANVIL_TYPE_STRUCT || type->kind == ANVIL_TYPE_ARRAY;
        if (!aggregate && !(scalar_access_type(type) && block_root(roots, root_count, instr->result)))
            continue;

        /* Counted for each object: splitting one turns its block
         * operations into accesses to the others. */
        size_t capacity;
        if (!instruction_count(func, &capacity))
        {
            result = ANVIL_PASS_RUN_ERROR;
            break;
        }

        aggregate_plan_t plan = { .capacity = capacity, .object_size = type->size, .big_endian = arch && arch->endian == ANVIL_ENDIAN_BIG };
        plan.addresses = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.addresses));
        plan.ranges = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.ranges));
        plan.rewrites = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.rewrites));
        plan.blocks = anvil_ctx_calloc(ctx, capacity, sizeof(*plan.blocks));
        if (!plan.addresses || !plan.ranges || !plan.rewrites || !plan.blocks)
        {
            free_plan(&plan);
            result = ANVIL_PASS_RUN_ERROR;
            break;
        }

        plan.addresses[plan.address_count++] = (aggregate_address_t){ .pointer = instr->result, .range = SIZE_MAX };
        bool eligible = true;
        for (size_t index = 0; eligible && index < plan.address_count; index++)
            eligible = collect_address_users(func, &uses, &plan, index);

        bool fits = eligible && partition_ranges(&plan);
        if (fits && !cover_blocks(ctx, arch, &plan, &fits))
        {
            result = ANVIL_PASS_RUN_ERROR;
        }
        else if (fits)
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

    free(roots);
    anvil_opt_uses_destroy(&uses);
    /* What splitting left in memory may be a table of constants. */
    for (anvil_instr_t *instr = func->entry->first; result != ANVIL_PASS_RUN_ERROR && instr; instr = instr->next)
    {
        if (instr->op != ANVIL_OP_ALLOCA || instr->num_operands)
            continue;
        anvil_pass_result_t table = local_table(ctx, func, instr);
        result = table == ANVIL_PASS_RUN_UNCHANGED ? result : table;
    }
    if (result != ANVIL_PASS_RUN_ERROR && anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        result = ANVIL_PASS_RUN_ERROR;
    return result;
}
