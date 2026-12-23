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

/* The instructions a block operation makes per slice (a copy: the other
 * pointer's byte view, offset and typed address, the load and the store; a
 * fill: the byte extended, replicated, converted, and the store). */
enum { BLOCK_PER_SLICE = 5 };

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
    if (result != ANVIL_PASS_RUN_ERROR && anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        result = ANVIL_PASS_RUN_ERROR;
    return result;
}
