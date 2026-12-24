/* Block memory operations lowered for code generation (doc/OPTIMIZATION.md,
 * "Block memory operations"): each operation the backend does not perform
 * in its own instructions (anvil_backend_ops_t.mem_lowering) becomes
 * straight loads and stores for a small constant size, a loop, or a call of
 * the module's routine.  Every instruction and block is made first; the
 * function changes only once all of them exist. */
#include "opt_utils.h"
#include "loop_utils.h"

#include <stdlib.h>
#include <string.h>

enum {
    /* The vector unit: 16 bytes, the vectors every target with vector loads takes. */
    MEM_VECTOR_BYTES = 16,
    /* A loop step: two units, so that targets pairing neighbouring accesses do;
     * a forward loop's step takes copies of them as runtime unrolling would
     * (mem_loop_copies). */
    MEM_LOOP_UNITS = ANVIL_OPT_MEM_LOOP_UNITS,
    MEM_STEP_UNITS = ANVIL_OPT_MEM_STEP_ACCESSES,
    /* The blocks an expansion's list starts with room for. */
    MEM_BLOCKS_INITIAL = 16,
};

/* What the target loads and stores. */
typedef struct {
    anvil_ctx_t *ctx;
    anvil_type_t *iptr;      /* the unsigned integer of the pointer's width (sizes and offsets) */
    anvil_type_t *distance;  /* its signed twin, for offsets below a base */
    anvil_type_t *byte;
    anvil_type_t *byte_ptr;
    unsigned word;           /* the widest scalar access, in bytes */
    anvil_type_t *vector;    /* MEM_VECTOR_BYTES of i8 when the target loads and stores them, else NULL */
    bool vector_splat;       /* the target splats an i8 into `vector` */
    bool big_endian;
    unsigned increment_bytes; /* the widest access that advances its base (anvil_arch_info_t), 0 for none */
    unsigned aligned_access_bytes; /* anvil_arch_info_t.aligned_access_bytes for the context's CPU */
} mem_target_t;

typedef struct {
    uint64_t offset;
    unsigned bytes;
} mem_chunk_t;

/* The instructions and blocks being made for one operation. */
typedef struct {
    const mem_target_t *t;
    anvil_func_t *func;
    anvil_block_t *block;            /* the block receiving instructions */
    anvil_block_t **blocks;          /* the blocks made, in order */
    size_t num_blocks;
    size_t blocks_capacity;
    bool is_volatile;
    bool failed;
    anvil_debug_loc_t loc;           /* the operation's, given to every instruction made but the PHIs */
} mem_emit_t;

static anvil_type_t *mem_int_type(const mem_target_t *t, unsigned bytes)
{
    return bytes == 1 ? t->byte : anvil_type_int_of_width(t->ctx, 8 * bytes, false);
}

/* The type compares hold chunks in: the word's width, unsigned (a byte's access type is signed). */
static anvil_type_t *mem_compare_type(const mem_target_t *t)
{
    return anvil_type_int_of_width(t->ctx, 8 * t->word, false);
}

/* The type of an access of `bytes`: an integer, or the vector. */
static anvil_type_t *mem_access_type(const mem_target_t *t, unsigned bytes)
{
    return bytes == MEM_VECTOR_BYTES ? t->vector : mem_int_type(t, bytes);
}

/* The widest access a step of `bytes` (a power of two) takes: the vector,
 * or a scalar of the word at most. */
static unsigned mem_access_width(const mem_target_t *t, unsigned bytes, bool vector)
{
    if (vector && t->vector && bytes >= MEM_VECTOR_BYTES)
        return MEM_VECTOR_BYTES;
    return bytes < t->word ? bytes : t->word;
}

/* The widest unit of an operation: the vector where it applies, the word otherwise. */
static unsigned mem_unit(const mem_target_t *t, anvil_op_t op)
{
    bool vector = t->vector && (op != ANVIL_OP_MEM_FILL || t->vector_splat) && op != ANVIL_OP_MEM_COMPARE;
    return vector ? MEM_VECTOR_BYTES : t->word;
}

/* The chunks of `size` bytes in units of `unit` and the narrower powers of
 * two the target accesses, the last one ending at the end and overlapping
 * the one before when `overlap`; how many (more than `limit` when they do
 * not fit). */
static unsigned mem_plan_chunks(const mem_target_t *t, uint64_t size, unsigned unit, bool overlap, mem_chunk_t *chunks, unsigned limit)
{
    unsigned count = 0;
    uint64_t offset = 0;
    for (unsigned width = unit; width && offset < size; width /= 2) {
        if (width != MEM_VECTOR_BYTES && width > t->word)
            continue;
        for (; size - offset >= width; offset += width) {
            if (count == limit)
                return limit + 1;
            chunks[count++] = (mem_chunk_t){offset, width};
        }
        if (overlap && offset < size && size >= width) {
            if (count == limit)
                return limit + 1;
            chunks[count++] = (mem_chunk_t){size - width, width};
            return count;
        }
    }
    return count;
}

/* The alignment an access of `width` bytes needs where accesses must sit at multiples of the smaller of their size and
 * `required` (0: none). */
static unsigned mem_needed_alignment(unsigned width, unsigned required)
{
    return required && required < width ? required : required ? width : 1;
}

/* What a target whose scalar accesses must be aligned (an access at a multiple of the smaller of its size and
 * `aligned_access_bytes`) accesses ranges `align`-aligned through: no access or vector of a width that alignment does
 * not meet. */
static mem_target_t mem_aligned_target(const mem_target_t *t, size_t align)
{
    mem_target_t aligned = *t;
    unsigned required = t->aligned_access_bytes;
    if (!required)
        return aligned;
    while (aligned.word > 1 && align % mem_needed_alignment(aligned.word, required))
        aligned.word /= 2;
    if (align % mem_needed_alignment(MEM_VECTOR_BYTES, required)) {
        aligned.vector = NULL;
        aligned.vector_splat = false;
    }
    return aligned;
}

static bool mem_note_block(mem_emit_t *e, anvil_block_t *block)
{
    if (e->num_blocks == e->blocks_capacity) {
        size_t capacity = e->blocks_capacity ? 2 * e->blocks_capacity : MEM_BLOCKS_INITIAL;
        anvil_block_t **grown = anvil_ctx_realloc(e->t->ctx, e->blocks, capacity * sizeof(*grown));
        if (!grown)
            return false;
        e->blocks = grown;
        e->blocks_capacity = capacity;
    }
    e->blocks[e->num_blocks++] = block;
    return true;
}

/* A new block of the expansion (appended to the function on commit). */
static anvil_block_t *mem_block(mem_emit_t *e, const char *name)
{
    if (e->failed)
        return NULL;
    anvil_block_t *block = anvil_block_prepare(e->func, name);
    if (!block || !mem_note_block(e, block)) {
        e->failed = true;
        return NULL;
    }
    return block;
}

static anvil_instr_t *mem_put(mem_emit_t *e, anvil_op_t op, anvil_type_t *type, anvil_value_t *const *operands, size_t count)
{
    if (e->failed || !e->block)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        if (!operands[i]) {
            e->failed = true;
            return NULL;
        }
    }
    anvil_instr_t *instr = anvil_instr_create(e->t->ctx, op, type ? type : e->t->ctx->type_void, NULL);
    if (!instr || !anvil_instr_add_operands(instr, operands, count)) {
        e->failed = true;
        return NULL;
    }
    instr->loc = e->loc;
    anvil_block_append_prepared(e->block, instr);
    return instr;
}

static anvil_value_t *mem_unary(mem_emit_t *e, anvil_op_t op, anvil_type_t *type, anvil_value_t *operand)
{
    anvil_instr_t *instr = mem_put(e, op, type, &operand, 1);
    return instr ? instr->result : NULL;
}

static anvil_value_t *mem_binary(mem_emit_t *e, anvil_op_t op, anvil_type_t *type, anvil_value_t *left, anvil_value_t *right)
{
    anvil_value_t *operands[] = {left, right};
    anvil_instr_t *instr = mem_put(e, op, type, operands, 2);
    return instr ? instr->result : NULL;
}

static anvil_value_t *mem_const(mem_emit_t *e, anvil_type_t *type, int64_t value)
{
    anvil_value_t *constant = e->failed ? NULL : anvil_opt_make_const_int(e->t->ctx, type, value);
    if (!constant)
        e->failed = true;
    return constant;
}

static void mem_branch(mem_emit_t *e, anvil_block_t *target)
{
    anvil_instr_t *branch = mem_put(e, ANVIL_OP_BR, NULL, NULL, 0);
    if (branch)
        branch->true_block = target;
}

static void mem_cond_branch(mem_emit_t *e, anvil_value_t *condition, anvil_block_t *yes, anvil_block_t *no)
{
    anvil_instr_t *branch = mem_put(e, ANVIL_OP_BR_COND, NULL, &condition, 1);
    if (branch) {
        branch->true_block = yes;
        branch->false_block = no;
    }
}

/* A PHI of `type` at the start of `block` (still empty) with room for `capacity` incoming values. */
static anvil_instr_t *mem_phi(mem_emit_t *e, anvil_block_t *block, anvil_type_t *type, size_t capacity)
{
    if (e->failed || !block)
        return NULL;
    anvil_instr_t *phi = anvil_opt_make_phi(e->t->ctx, type, capacity, NULL);
    if (!phi) {
        e->failed = true;
        return NULL;
    }
    anvil_block_append_prepared(block, phi);
    return phi;
}

/* A defect of the lowering itself, not a lack of memory: named on the context, the expansion abandoned. */
static void mem_defect(mem_emit_t *e, const char *what)
{
    if (!e->failed)
        anvil_set_error(e->t->ctx, ANVIL_ERR_CODEGEN, "block memory lowering: %s", what);
    e->failed = true;
}

static void mem_incoming(mem_emit_t *e, anvil_instr_t *phi, anvil_value_t *value, anvil_block_t *from)
{
    if (e->failed || !phi || !value || !from) {
        e->failed = true;
        return;
    }
    if (phi->num_phi_incoming == phi->phi_capacity) {
        mem_defect(e, "more incoming values than a PHI was made for");
        return;
    }
    anvil_opt_phi_append(phi, value, from);
}

/* `value` (an integer) as an integer of `type`, by its bits: extended with zeros, truncated, or reinterpreted (a
 * constant by its bits within its own width). */
static anvil_value_t *mem_resize(mem_emit_t *e, anvil_value_t *value, anvil_type_t *type)
{
    if (!value)
        e->failed = true;
    if (e->failed)
        return NULL;
    if (anvil_types_equal(value->type, type))
        return value;
    unsigned from = anvil_type_bit_width(value->type), to = anvil_type_bit_width(type);
    if (anvil_opt_is_const_int(value))
        return mem_const(e, type, (int64_t)anvil_const_int_bits(value));
    return mem_unary(e, anvil_opt_resize_op(from, to, false), type, value);
}

/* An operand pointer (a pointer or a data global) as an i8 pointer. */
static anvil_value_t *mem_byte_pointer(mem_emit_t *e, anvil_value_t *pointer)
{
    if (e->failed)
        return NULL;
    if (pointer->kind == ANVIL_VAL_GLOBAL) {
        anvil_value_t *bytes = anvil_opt_global_bytes(pointer, e->t->byte_ptr);
        if (!bytes)
            e->failed = true;
        return bytes;
    }
    if (anvil_types_equal(pointer->type, e->t->byte_ptr))
        return pointer;
    return mem_unary(e, ANVIL_OP_BITCAST, e->t->byte_ptr, pointer);
}

/* The address `offset` bytes (an iptr value) past `base` (an i8 pointer), as a pointer to `type`. */
static anvil_value_t *mem_address(mem_emit_t *e, anvil_value_t *base, anvil_value_t *offset, anvil_type_t *type)
{
    anvil_value_t *address = base;
    if (!offset || !anvil_opt_is_zero(offset)) {
        anvil_value_t *operands[] = {base, offset};
        anvil_instr_t *gep = mem_put(e, ANVIL_OP_GEP, e->t->byte_ptr, operands, 2);
        if (!gep)
            return NULL;
        gep->aux_type = e->t->byte;
        address = gep->result;
    }
    if (!type || type == e->t->byte)
        return address;
    anvil_type_t *pointer = anvil_type_ptr(e->t->ctx, type);
    return pointer ? mem_unary(e, ANVIL_OP_BITCAST, pointer, address) : NULL;
}

/* The accesses carry their types' natural alignment: the IR has no smaller one.  On a target that takes misaligned
 * scalar accesses (and the vector ones the cost hooks accept) they are at any byte offset; on one that does not, at
 * the alignment it requires (mem_aligned_target, mem_split_alignment, doc/IR.md). */
static anvil_value_t *mem_load(mem_emit_t *e, anvil_value_t *base, anvil_value_t *offset, unsigned bytes)
{
    anvil_type_t *type = mem_access_type(e->t, bytes);
    anvil_value_t *address = mem_address(e, base, offset, type);
    anvil_instr_t *load = address ? mem_put(e, ANVIL_OP_LOAD, type, &address, 1) : NULL;
    if (!load)
        return NULL;
    load->memory_access.is_volatile = e->is_volatile;
    return load->result;
}

static void mem_store(mem_emit_t *e, anvil_value_t *value, anvil_value_t *base, anvil_value_t *offset, unsigned bytes)
{
    anvil_value_t *address = value ? mem_address(e, base, offset, mem_access_type(e->t, bytes)) : NULL;
    anvil_value_t *operands[] = {value, address};
    anvil_instr_t *store = address ? mem_put(e, ANVIL_OP_STORE, NULL, operands, 2) : NULL;
    if (store)
        store->memory_access.is_volatile = e->is_volatile;
    else
        e->failed = true;
}

/* `offset` (an iptr value) plus `amount` bytes. */
static anvil_value_t *mem_offset(mem_emit_t *e, anvil_value_t *offset, uint64_t amount)
{
    if (!amount)
        return offset;
    if (offset && anvil_opt_is_const_int(offset))
        return mem_const(e, e->t->iptr, offset->data.i + (int64_t)amount);
    return mem_binary(e, ANVIL_OP_ADD, e->t->iptr, offset, mem_const(e, e->t->iptr, (int64_t)amount));
}

/* The fill value for accesses of each width (indexed by their bytes), made on first use. */
typedef struct {
    anvil_value_t *byte;     /* the operation's value, as an i8 */
    anvil_value_t *widths[MEM_VECTOR_BYTES + 1];
} mem_fill_t;

static anvil_value_t *mem_fill_value(mem_emit_t *e, mem_fill_t *fill, unsigned bytes)
{
    if (bytes > MEM_VECTOR_BYTES)
        return NULL;
    if (fill->widths[bytes])
        return fill->widths[bytes];
    anvil_value_t *value = NULL;
    if (bytes == 1)
        value = fill->byte;
    else if (bytes == MEM_VECTOR_BYTES)
        value = mem_unary(e, ANVIL_OP_SPLAT, e->t->vector, fill->byte);
    else {
        anvil_type_t *type = mem_int_type(e->t, bytes);
        if (anvil_opt_is_const_int(fill->byte))
            value = mem_const(e, type, (int64_t)anvil_opt_replicated_byte((uint8_t)fill->byte->data.i, bytes));
        else
            value = mem_binary(e, ANVIL_OP_MUL, type, mem_resize(e, fill->byte, type), mem_const(e, type, (int64_t)anvil_opt_replicated_byte(1, bytes)));
    }
    fill->widths[bytes] = value;
    return value;
}

/* The copies of a forward loop's step of MEM_LOOP_UNITS units, as runtime unrolling gives a loop of its accesses
 * (anvil_opt_unroll_factor): a copy's or a move's loads and stores, a fill's stores; one below ANVIL_OPT_STANDARD,
 * where runtime unrolling does not run. */
static unsigned mem_loop_copies(const mem_target_t *t, anvil_op_t op)
{
    if (anvil_ctx_get_opt_level(t->ctx) < ANVIL_OPT_STANDARD)
        return 1;
    anvil_unroll_policy_t policy = anvil_opt_unroll_policy(t->ctx);
    return anvil_opt_unroll_factor(&policy, op == ANVIL_OP_MEM_FILL ? MEM_LOOP_UNITS : 2 * MEM_LOOP_UNITS);
}

/* One step of a copy, a move or a fill: `bytes` (a power of two) at `offset` (an iptr value) of both ranges, in the
 * widest accesses of the operation, MEM_LOOP_UNITS at a time from the lowest address, every load of each group
 * before its stores.  A backward move's steps are one group (its destination may overlap the source a step reads);
 * a forward move's destination lies below its source, so a group's stores reach no byte a later group reads. */
static void mem_step(mem_emit_t *e, anvil_op_t op, anvil_value_t *dst, anvil_value_t *src, mem_fill_t *fill, anvil_value_t *offset, unsigned bytes)
{
    unsigned width = mem_access_width(e->t, bytes, mem_unit(e->t, op) == MEM_VECTOR_BYTES);
    unsigned count = bytes / width;
    if (count > MEM_STEP_UNITS) {
        mem_defect(e, "a step of more accesses than its loop takes");
        return;
    }
    for (unsigned first = 0; first < count; first += MEM_LOOP_UNITS) {
        anvil_value_t *offsets[MEM_LOOP_UNITS], *values[MEM_LOOP_UNITS];
        unsigned group = count - first < MEM_LOOP_UNITS ? count - first : MEM_LOOP_UNITS;
        for (unsigned i = 0; i < group; i++) {
            offsets[i] = mem_offset(e, offset, (uint64_t)(first + i) * width);
            values[i] = op == ANVIL_OP_MEM_FILL ? mem_fill_value(e, fill, width) : mem_load(e, src, offsets[i], width);
        }
        for (unsigned i = 0; i < group; i++)
            mem_store(e, values[i], dst, offsets[i], width);
    }
}

/* The chunks of a copy, a move or a fill, straight: a copy's in pairs (each pair's loads, then its stores), a move's
 * loads all before its stores. */
static void mem_straight(mem_emit_t *e, anvil_op_t op, anvil_value_t *dst, anvil_value_t *src, mem_fill_t *fill, const mem_chunk_t *chunks,
                         unsigned count)
{
    unsigned group = op == ANVIL_OP_MEM_MOVE ? count : MEM_LOOP_UNITS;
    for (unsigned first = 0; first < count; first += group) {
        anvil_value_t *offsets[ANVIL_OPT_MEM_STRAIGHT_ACCESSES], *values[ANVIL_OPT_MEM_STRAIGHT_ACCESSES];
        unsigned end = first + group < count ? first + group : count;
        for (unsigned i = first; i < end; i++) {
            offsets[i] = mem_const(e, e->t->iptr, (int64_t)chunks[i].offset);
            values[i] = op == ANVIL_OP_MEM_FILL ? mem_fill_value(e, fill, chunks[i].bytes) : mem_load(e, src, offsets[i], chunks[i].bytes);
        }
        for (unsigned i = first; i < end; i++)
            mem_store(e, values[i], dst, offsets[i], chunks[i].bytes);
    }
}

/* A chunk of both ranges of a compare, loaded and as the byte order of memory reads it: the most significant byte
 * first (byte-reversed on a little-endian target), extended to the word. */
static void mem_compare_chunk(mem_emit_t *e, anvil_value_t *a, anvil_value_t *b, anvil_value_t *offset, unsigned bytes, bool ordered,
                              anvil_value_t **left, anvil_value_t **right)
{
    anvil_type_t *word = mem_compare_type(e->t);
    anvil_value_t *values[] = {mem_load(e, a, offset, bytes), mem_load(e, b, offset, bytes)};
    for (unsigned side = 0; side < 2; side++) {
        if (ordered && bytes > 1 && !e->t->big_endian)
            values[side] = mem_unary(e, ANVIL_OP_BSWAP, mem_int_type(e->t, bytes), values[side]);
        values[side] = mem_resize(e, values[side], word);
    }
    *left = values[0];
    *right = values[1];
}

/* A compare whose readers only test it against zero, straight: the differences of every chunk ORed together. */
static anvil_value_t *mem_compare_equal(mem_emit_t *e, anvil_value_t *a, anvil_value_t *b, const mem_chunk_t *chunks, unsigned count)
{
    anvil_type_t *word = mem_compare_type(e->t);
    anvil_value_t *differences = NULL;
    for (unsigned i = 0; i < count; i++) {
        anvil_value_t *left, *right;
        mem_compare_chunk(e, a, b, mem_const(e, e->t->iptr, (int64_t)chunks[i].offset), chunks[i].bytes, false, &left, &right);
        anvil_value_t *difference = mem_binary(e, ANVIL_OP_XOR, word, left, right);
        differences = differences ? mem_binary(e, ANVIL_OP_OR, word, differences, difference) : difference;
    }
    anvil_value_t *unequal = mem_binary(e, ANVIL_OP_CMP_NE, e->t->ctx->type_i1, differences, mem_const(e, word, 0));
    return mem_unary(e, ANVIL_OP_ZEXT, e->t->ctx->type_i32, unequal);
}

/* -1 or 1 as `left` is below or above `right` (unsigned words that differ). */
static anvil_value_t *mem_order(mem_emit_t *e, anvil_value_t *left, anvil_value_t *right)
{
    anvil_type_t *i32 = e->t->ctx->type_i32;
    anvil_value_t *below = mem_binary(e, ANVIL_OP_CMP_ULT, e->t->ctx->type_i1, left, right);
    anvil_value_t *operands[] = {below, mem_const(e, i32, -1), mem_const(e, i32, 1)};
    anvil_instr_t *select = mem_put(e, ANVIL_OP_SELECT, i32, operands, 3);
    return select ? select->result : NULL;
}

/* A three-way compare, straight: a block per chunk branching to the order of the first chunks that differ; the
 * result, a PHI at the start of `rest`. */
static anvil_value_t *mem_compare_ordered(mem_emit_t *e, anvil_value_t *a, anvil_value_t *b, const mem_chunk_t *chunks, unsigned count,
                                          anvil_block_t *rest)
{
    anvil_type_t *word = mem_compare_type(e->t);
    anvil_block_t *differ = mem_block(e, "mem.differ");
    anvil_instr_t *result = mem_phi(e, rest, e->t->ctx->type_i32, 2);
    anvil_instr_t *lefts = mem_phi(e, differ, word, count), *rights = mem_phi(e, differ, word, count);
    for (unsigned i = 0; i < count && !e->failed; i++) {
        anvil_value_t *left, *right;
        mem_compare_chunk(e, a, b, mem_const(e, e->t->iptr, (int64_t)chunks[i].offset), chunks[i].bytes, true, &left, &right);
        anvil_block_t *next = i + 1 < count ? mem_block(e, "mem.chunk") : rest;
        mem_incoming(e, lefts, left, e->block);
        mem_incoming(e, rights, right, e->block);
        if (i + 1 == count)
            mem_incoming(e, result, mem_const(e, e->t->ctx->type_i32, 0), e->block);
        mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_NE, e->t->ctx->type_i1, left, right), differ, next);
        e->block = next;
    }
    e->block = differ;
    mem_incoming(e, result, mem_order(e, lefts ? lefts->result : NULL, rights ? rights->result : NULL), differ);
    mem_branch(e, rest);
    e->block = rest;
    return result ? result->result : NULL;
}

/* The size operand as an iptr, its value when constant. */
static bool mem_constant_size(const anvil_value_t *size, uint64_t *bytes)
{
    if (!anvil_opt_is_const_int(size))
        return false;
    *bytes = anvil_const_int_bits(size);
    return true;
}

/* Whether `size` has bit `bytes` (a power of two): after the whole steps
 * of twice as many, whether a part of `bytes` remains. */
static anvil_value_t *mem_size_bit(mem_emit_t *e, anvil_value_t *size, unsigned bytes)
{
    anvil_value_t *bit = mem_binary(e, ANVIL_OP_AND, e->t->iptr, size, mem_const(e, e->t->iptr, bytes));
    return mem_binary(e, ANVIL_OP_CMP_NE, e->t->ctx->type_i1, bit, mem_const(e, e->t->iptr, 0));
}

/* The shift that multiplies by a loop's step, a power of two. */
static int mem_step_shift(mem_emit_t *e, unsigned step)
{
    int shift = 0;
    if (!anvil_opt_power_of_two_bits(step, &shift))
        mem_defect(e, "a loop step that is no power of two");
    return shift;
}

/* Whether a loop of `op` steps counts its passes: an index of offset pass * step, where the loop's accesses advance
 * their base, so that the late loop strength reduction of codegen preparation makes the offsets pointers that
 * advance and the pass a counter.  Elsewhere the index is the byte offset itself, which the accesses fold. */
static bool mem_counted(const mem_target_t *t, anvil_op_t op, unsigned step)
{
    return mem_access_width(t, step, mem_unit(t, op) == MEM_VECTOR_BYTES) <= t->increment_bytes;
}

/* The byte offset a loop's index stands for. */
static anvil_value_t *mem_index_offset(mem_emit_t *e, bool counted, anvil_value_t *index, int shift)
{
    return counted ? mem_binary(e, ANVIL_OP_SHL, e->t->iptr, index, mem_const(e, e->t->iptr, shift)) : index;
}

/* A forward loop over the `size` bytes: size / step steps of `step` bytes (a power of two) from the start, whose
 * index (mem_counted) only the test and the offsets read; then the rest in steps of half as many and less, each
 * where the size has its bit (a constant size's bits chosen here); continues in `rest`.  The loop starts in the
 * current block. */
static void mem_forward_loop(mem_emit_t *e, anvil_op_t op, anvil_value_t *dst, anvil_value_t *src, mem_fill_t *fill, anvil_value_t *size,
                             unsigned step, anvil_block_t *rest)
{
    anvil_type_t *i1 = e->t->ctx->type_i1;
    /* A fill's values of every width, before the loop: each step and the rest read them. */
    bool vector = mem_unit(e->t, op) == MEM_VECTOR_BYTES;
    for (unsigned bytes = step; op == ANVIL_OP_MEM_FILL && bytes; bytes /= 2)
        mem_fill_value(e, fill, mem_access_width(e->t, bytes, vector));
    bool counted = mem_counted(e->t, op, step);
    int shift = mem_step_shift(e, step);
    uint64_t known = 0;
    bool constant = mem_constant_size(size, &known);
    anvil_value_t *whole = constant ? mem_const(e, e->t->iptr, (int64_t)(known & -(uint64_t)step))
                                    : mem_binary(e, ANVIL_OP_AND, e->t->iptr, size, mem_const(e, e->t->iptr, -(int64_t)step));
    anvil_value_t *limit = !counted ? whole
                           : constant ? mem_const(e, e->t->iptr, (int64_t)(known >> shift))
                                      : mem_binary(e, ANVIL_OP_SHR, e->t->iptr, size, mem_const(e, e->t->iptr, shift));
    anvil_block_t *entry = e->block, *head = mem_block(e, "mem.loop"), *body = mem_block(e, "mem.body");
    mem_branch(e, head);
    anvil_instr_t *index = mem_phi(e, head, e->t->iptr, 2);
    anvil_value_t *at = index ? index->result : NULL;
    e->block = head;
    anvil_block_t *tail = mem_block(e, "mem.tail");
    mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_NE, i1, at, limit), body, tail);
    e->block = body;
    mem_step(e, op, dst, src, fill, mem_index_offset(e, counted, at, shift), step);
    anvil_value_t *next = mem_offset(e, at, counted ? 1 : step);
    mem_branch(e, head);
    mem_incoming(e, index, mem_const(e, e->t->iptr, 0), entry);
    mem_incoming(e, index, next, body);
    /* The rest is below `step` bytes: each half once at most. */
    anvil_block_t *from_test = head, *from_step = NULL;
    anvil_value_t *tested = whole, *stepped = NULL;
    e->block = tail;
    if (constant) {
        uint64_t offset = known & -(uint64_t)step;
        for (unsigned bytes = step / 2; bytes && !e->failed; bytes /= 2) {
            if (known & bytes) {
                mem_step(e, op, dst, src, fill, mem_const(e, e->t->iptr, (int64_t)offset), bytes);
                offset += bytes;
            }
        }
        mem_branch(e, rest);
        e->block = rest;
        return;
    }
    for (unsigned bytes = step / 2; bytes && !e->failed; bytes /= 2) {
        anvil_value_t *offset = tested;
        if (from_step) {
            anvil_instr_t *phi = mem_phi(e, e->block, e->t->iptr, 2);
            mem_incoming(e, phi, tested, from_test);
            mem_incoming(e, phi, stepped, from_step);
            offset = phi ? phi->result : NULL;
        }
        anvil_block_t *test = e->block, *once = mem_block(e, "mem.part");
        anvil_block_t *after = bytes > 1 ? mem_block(e, "mem.tail") : rest;
        mem_cond_branch(e, mem_size_bit(e, size, bytes), once, after);
        e->block = once;
        mem_step(e, op, dst, src, fill, offset, bytes);
        stepped = mem_offset(e, offset, bytes);
        mem_branch(e, after);
        from_test = test;
        from_step = once;
        tested = offset;
        e->block = after;
    }
}

/* The same backward, from the end down to the size's remainder by the step: a move whose destination starts
 * inside its source.  Counted, pass k from size / step down to 1 moves the step at (size mod step) + (k - 1) * step,
 * k * step past both bases moved back by the step less that remainder (modular address arithmetic); otherwise the
 * index is the end of the step, from the size down to the remainder. */
static void mem_backward_loop(mem_emit_t *e, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size, unsigned step, anvil_block_t *rest)
{
    anvil_type_t *i1 = e->t->ctx->type_i1;
    bool counted = mem_counted(e->t, ANVIL_OP_MEM_MOVE, step);
    int shift = mem_step_shift(e, step);
    anvil_value_t *part = mem_binary(e, ANVIL_OP_AND, e->t->iptr, size, mem_const(e, e->t->iptr, (int64_t)step - 1));
    anvil_value_t *first = size, *limit = part, *dst_base = dst, *src_base = src;
    if (counted) {
        anvil_value_t *low = mem_binary(e, ANVIL_OP_SUB, e->t->distance, mem_resize(e, part, e->t->distance), mem_const(e, e->t->distance, step));
        first = mem_binary(e, ANVIL_OP_SHR, e->t->iptr, size, mem_const(e, e->t->iptr, shift));
        limit = mem_const(e, e->t->iptr, 0);
        dst_base = mem_address(e, dst, low, NULL);
        src_base = mem_address(e, src, low, NULL);
    }
    anvil_block_t *entry = e->block, *head = mem_block(e, "mem.back"), *body = mem_block(e, "mem.body");
    mem_branch(e, head);
    anvil_instr_t *index = mem_phi(e, head, e->t->iptr, 2);
    anvil_value_t *at = index ? index->result : NULL;
    e->block = head;
    anvil_block_t *tail = mem_block(e, "mem.tail");
    mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_NE, i1, at, limit), body, tail);
    e->block = body;
    anvil_value_t *start = counted ? mem_index_offset(e, counted, at, shift) : mem_binary(e, ANVIL_OP_SUB, e->t->iptr, at, mem_const(e, e->t->iptr, step));
    mem_step(e, ANVIL_OP_MEM_MOVE, dst_base, src_base, NULL, start, step);
    anvil_value_t *next = counted ? mem_binary(e, ANVIL_OP_SUB, e->t->iptr, at, mem_const(e, e->t->iptr, 1)) : start;
    mem_branch(e, head);
    mem_incoming(e, index, first, entry);
    mem_incoming(e, index, next, body);
    anvil_block_t *from_test = head, *from_step = NULL;
    anvil_value_t *tested = part, *stepped = NULL;
    e->block = tail;
    for (unsigned bytes = step / 2; bytes && !e->failed; bytes /= 2) {
        anvil_value_t *bound = tested;
        if (from_step) {
            anvil_instr_t *phi = mem_phi(e, e->block, e->t->iptr, 2);
            mem_incoming(e, phi, tested, from_test);
            mem_incoming(e, phi, stepped, from_step);
            bound = phi ? phi->result : NULL;
        }
        anvil_block_t *test = e->block, *once = mem_block(e, "mem.part");
        anvil_block_t *after = bytes > 1 ? mem_block(e, "mem.tail") : rest;
        mem_cond_branch(e, mem_size_bit(e, size, bytes), once, after);
        e->block = once;
        stepped = mem_binary(e, ANVIL_OP_SUB, e->t->iptr, bound, mem_const(e, e->t->iptr, bytes));
        mem_step(e, ANVIL_OP_MEM_MOVE, dst, src, NULL, stepped, bytes);
        mem_branch(e, after);
        from_test = test;
        from_step = once;
        tested = bound;
        e->block = after;
    }
}

/* A compare in a loop over the `size` bytes: words while they are equal (where `words`), then bytes from the first
 * word that differs (or the rest) to the first byte that differs, its difference into `result` at `rest`; when all are
 * equal, 0 into `result` at `rest`, or a branch to `equal` where it is not NULL.  Continues in `rest`. */
static void mem_compare_loop(mem_emit_t *e, anvil_value_t *a, anvil_value_t *b, anvil_value_t *size, bool words, anvil_block_t *equal,
                             anvil_instr_t *result, anvil_block_t *rest)
{
    anvil_type_t *i1 = e->t->ctx->type_i1, *i32 = e->t->ctx->type_i32;
    unsigned word = e->t->word;
    anvil_block_t *entry = e->block;
    anvil_block_t *bytes = mem_block(e, "mem.bytes"), *byte_body = mem_block(e, "mem.byte"), *byte_next = mem_block(e, "mem.next");
    anvil_instr_t *from = mem_phi(e, bytes, e->t->iptr, words ? 3 : 2);
    if (words) {
        anvil_block_t *head = mem_block(e, "mem.loop"), *body = mem_block(e, "mem.body"), *next = mem_block(e, "mem.next");
        mem_branch(e, head);
        anvil_instr_t *index = mem_phi(e, head, e->t->iptr, 2);
        anvil_value_t *at = index ? index->result : NULL;
        e->block = head;
        anvil_value_t *left = mem_binary(e, ANVIL_OP_SUB, e->t->iptr, size, at);
        mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_UGE, i1, left, mem_const(e, e->t->iptr, word)), body, bytes);
        mem_incoming(e, from, at, head);
        e->block = body;
        anvil_value_t *x, *y;
        mem_compare_chunk(e, a, b, at, word, false, &x, &y);
        mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_EQ, i1, x, y), next, bytes);
        mem_incoming(e, from, at, body);
        e->block = next;
        anvil_value_t *stepped = mem_offset(e, at, word);
        mem_branch(e, head);
        mem_incoming(e, index, mem_const(e, e->t->iptr, 0), entry);
        mem_incoming(e, index, stepped, next);
    } else {
        mem_branch(e, bytes);
        mem_incoming(e, from, mem_const(e, e->t->iptr, 0), entry);
    }
    e->block = bytes;
    anvil_value_t *position = from ? from->result : NULL;
    if (!equal)
        mem_incoming(e, result, mem_const(e, i32, 0), bytes);
    mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_ULT, i1, position, size), byte_body, equal ? equal : rest);
    e->block = byte_body;
    anvil_value_t *p = mem_load(e, a, position, 1), *q = mem_load(e, b, position, 1);
    anvil_value_t *difference = mem_binary(e, ANVIL_OP_SUB, i32, mem_resize(e, p, i32), mem_resize(e, q, i32));
    mem_incoming(e, result, difference, byte_body);
    mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_NE, i1, p, q), rest, byte_next);
    e->block = byte_next;
    mem_incoming(e, from, mem_offset(e, position, 1), byte_next);
    mem_branch(e, bytes);
    e->block = rest;
}

/* The `edge` bytes, fewer than `required` (a power of two), between the destination's start and its first multiple of
 * `required` (`from_end` false), or from its last multiple to its end, the destination then being that multiple and
 * `edge` the offset of its end: each power of two of `edge` once, the smallest first, so that the b bytes of each sit at
 * a multiple of b (from the start at edge & (b - 1), from the end at edge & -2b).  Continues in `rest`. */
static void mem_edge(mem_emit_t *e, anvil_op_t op, anvil_value_t *dst, anvil_value_t *src, mem_fill_t *fill, anvil_value_t *edge, unsigned required,
                     bool from_end, anvil_block_t *rest)
{
    anvil_type_t *iptr = e->t->iptr, *i1 = e->t->ctx->type_i1;
    /* Every part's fill value before the first branch, so that each dominates the parts that store it. */
    for (unsigned bytes = 1; op == ANVIL_OP_MEM_FILL && bytes < required; bytes *= 2)
        mem_fill_value(e, fill, mem_access_width(e->t, bytes, mem_unit(e->t, op) == MEM_VECTOR_BYTES));
    for (unsigned bytes = 1; bytes < required && !e->failed; bytes *= 2) {
        anvil_block_t *once = mem_block(e, "mem.part"), *after = bytes * 2 < required ? mem_block(e, "mem.edge") : rest;
        anvil_value_t *bit = mem_binary(e, ANVIL_OP_AND, iptr, edge, mem_const(e, iptr, bytes));
        mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_NE, i1, bit, mem_const(e, iptr, 0)), once, after);
        e->block = once;
        int64_t mask = from_end ? -(int64_t)(2 * bytes) : (int64_t)bytes - 1;
        mem_step(e, op, dst, src, fill, mem_binary(e, ANVIL_OP_AND, iptr, edge, mem_const(e, iptr, mask)), bytes);
        mem_branch(e, after);
        e->block = after;
    }
}

/* The bytes below the alignment accesses need: aligned_access_bytes - 1. */
static anvil_value_t *mem_alignment_mask(mem_emit_t *e)
{
    return mem_const(e, e->t->iptr, (int64_t)e->t->aligned_access_bytes - 1);
}

typedef struct {
    anvil_value_t *edge;
    anvil_block_t *aligned;   /* the edge's bytes, then the rest at the alignment */
    anvil_block_t *unaligned; /* the narrow expansion throughout */
} mem_alignment_split_t;

/* Where scalar accesses must be aligned (`aligned_access_bytes`, a power of two) and the ranges are not known to be,
 * the part of a loop expansion chosen when it runs: `edge` is the destination's bytes from its start up to its first
 * aligned address (`from_end` false) or from its last one to its end; the expansion goes on in `aligned` where the
 * edge is within the `size` and the ranges agree below that alignment (`src` NULL: a fill), in `unaligned`
 * otherwise. */
static void mem_split_alignment(mem_emit_t *e, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size, bool from_end, mem_alignment_split_t *split)
{
    anvil_type_t *iptr = e->t->iptr, *i1 = e->t->ctx->type_i1;
    anvil_value_t *mask = mem_alignment_mask(e);
    anvil_value_t *start = mem_unary(e, ANVIL_OP_PTRTOINT, iptr, dst);
    /* From the start (-dst) & mask, the bytes up to the next multiple; from the end (dst + size) & mask, those past
     * the last one. */
    anvil_value_t *edge = from_end ? mem_binary(e, ANVIL_OP_ADD, iptr, start, size) : mem_binary(e, ANVIL_OP_SUB, iptr, mem_const(e, iptr, 0), start);
    split->edge = mem_binary(e, ANVIL_OP_AND, iptr, edge, mask);
    split->aligned = mem_block(e, "mem.align");
    split->unaligned = mem_block(e, "mem.unaligned");
    anvil_block_t *agree = src ? mem_block(e, "mem.agree") : split->aligned;
    mem_cond_branch(e, mem_binary(e, ANVIL_OP_CMP_ULE, i1, split->edge, size), agree, split->unaligned);
    if (!src)
        return;
    e->block = agree;
    anvil_value_t *apart = mem_binary(e, ANVIL_OP_XOR, iptr, start, mem_unary(e, ANVIL_OP_PTRTOINT, iptr, src));
    anvil_value_t *agreeing = mem_binary(e, ANVIL_OP_CMP_EQ, i1, mem_binary(e, ANVIL_OP_AND, iptr, apart, mask), mem_const(e, iptr, 0));
    mem_cond_branch(e, agreeing, split->aligned, split->unaligned);
}

/* The ranges past a forward edge of `edge` bytes. */
static void mem_past_edge(mem_emit_t *e, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size, anvil_value_t *edge,
                          anvil_value_t **rest_dst, anvil_value_t **rest_src, anvil_value_t **rest_size)
{
    *rest_dst = mem_address(e, dst, edge, NULL);
    *rest_src = src ? mem_address(e, src, edge, NULL) : NULL;
    *rest_size = mem_binary(e, ANVIL_OP_SUB, e->t->iptr, size, edge);
}

/* A copy, a fill or a forward move over the `size` bytes of ranges below the alignment their accesses need: the
 * narrow target's loop (e->t) where the split finds them unaligned, otherwise the edge up to the destination's aligned
 * address and the `wide` target's loop from there (each part of b bytes of the edge sits at a multiple of b, so the
 * wide target's accesses of it are aligned); continues in `rest`. */
static void mem_forward_aligning(mem_emit_t *e, const mem_target_t *wide, anvil_op_t op, anvil_value_t *dst, anvil_value_t *src,
                                 const mem_fill_t *fill, anvil_value_t *size, anvil_block_t *rest)
{
    const mem_target_t *narrow = e->t;
    anvil_value_t *byte = fill ? fill->byte : NULL;
    mem_alignment_split_t split;
    mem_split_alignment(e, dst, src, size, false, &split);
    e->block = split.unaligned;
    mem_fill_t bytes_fill = {.byte = byte};
    mem_forward_loop(e, op, dst, src, &bytes_fill, size, MEM_LOOP_UNITS * mem_unit(narrow, op), rest);
    e->block = split.aligned;
    anvil_block_t *aligned = mem_block(e, "mem.aligned");
    mem_fill_t edge_fill = {.byte = byte}, wide_fill = {.byte = byte};
    e->t = wide;
    mem_edge(e, op, dst, src, &edge_fill, split.edge, narrow->aligned_access_bytes, false, aligned);
    e->block = aligned;
    anvil_value_t *rest_dst, *rest_src, *rest_size;
    mem_past_edge(e, dst, src, size, split.edge, &rest_dst, &rest_src, &rest_size);
    mem_forward_loop(e, op, rest_dst, rest_src, &wide_fill, rest_size, MEM_LOOP_UNITS * mem_unit(wide, op), rest);
    e->t = narrow;
}

/* The same for a move from the end: the edge past the destination's last aligned address first; where unaligned, the
 * narrow target no wider than the size's alignment (`size_align`) keeps the end's accesses aligned.  Ranges known
 * aligned (`ranges_aligned`) need no split: the edge is the size's bytes below the alignment, within the size. */
static void mem_backward_aligning(mem_emit_t *e, const mem_target_t *wide, anvil_value_t *dst, anvil_value_t *src, anvil_value_t *size,
                                  bool ranges_aligned, size_t size_align, anvil_block_t *rest)
{
    const mem_target_t *narrow = e->t;
    unsigned required = narrow->aligned_access_bytes;
    anvil_value_t *edge = NULL;
    if (ranges_aligned) {
        edge = mem_binary(e, ANVIL_OP_AND, narrow->iptr, size, mem_alignment_mask(e));
    } else {
        mem_alignment_split_t split;
        mem_split_alignment(e, dst, src, size, true, &split);
        e->block = split.unaligned;
        mem_target_t from_end = mem_aligned_target(narrow, size_align);
        e->t = &from_end;
        mem_backward_loop(e, dst, src, size, MEM_LOOP_UNITS * mem_unit(&from_end, ANVIL_OP_MEM_MOVE), rest);
        e->t = narrow;
        e->block = split.aligned;
        edge = split.edge;
    }
    anvil_block_t *aligned = mem_block(e, "mem.aligned");
    anvil_value_t *start = mem_binary(e, ANVIL_OP_SUB, narrow->iptr, size, edge);
    anvil_value_t *edge_dst = mem_address(e, dst, start, NULL), *edge_src = mem_address(e, src, start, NULL);
    e->t = wide;
    mem_edge(e, ANVIL_OP_MEM_MOVE, edge_dst, edge_src, NULL, edge, required, true, aligned);
    e->block = aligned;
    mem_backward_loop(e, dst, src, start, MEM_LOOP_UNITS * mem_unit(wide, ANVIL_OP_MEM_MOVE), rest);
    e->t = narrow;
}

/* A compare over the `size` bytes of ranges below the alignment their accesses need: bytes where the split finds them
 * unaligned, otherwise the bytes up to the first one's aligned address, then the `wide` target's words from there. */
static void mem_compare_aligning(mem_emit_t *e, const mem_target_t *wide, anvil_value_t *a, anvil_value_t *b, anvil_value_t *size,
                                 anvil_instr_t *result, anvil_block_t *rest)
{
    const mem_target_t *narrow = e->t;
    mem_alignment_split_t split;
    mem_split_alignment(e, a, b, size, false, &split);
    e->block = split.unaligned;
    mem_compare_loop(e, a, b, size, narrow->word > 1, NULL, result, rest);
    e->block = split.aligned;
    anvil_block_t *aligned = mem_block(e, "mem.aligned");
    mem_compare_loop(e, a, b, split.edge, false, aligned, result, rest);
    e->block = aligned;
    anvil_value_t *rest_a, *rest_b, *rest_size;
    mem_past_edge(e, a, b, size, split.edge, &rest_a, &rest_b, &rest_size);
    e->t = wide;
    mem_compare_loop(e, rest_a, rest_b, rest_size, true, NULL, result, rest);
    e->t = narrow;
}

/* Whether every reader of a compare's result tests it against zero for equality. */
static bool mem_equality_only(const anvil_func_t *func, const anvil_value_t *result)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            for (size_t i = 0; i < instr->num_operands; i++) {
                if (instr->operands[i] != result)
                    continue;
                bool equality = (instr->op == ANVIL_OP_CMP_EQ || instr->op == ANVIL_OP_CMP_NE) && instr->num_operands == 2 &&
                                anvil_opt_is_zero(instr->operands[1 - i]);
                if (!equality)
                    return false;
            }
        }
    }
    return true;
}

/* The module's routine for `op` (*routine; NULL when none is registered, the module has a symbol of its name of
 * another shape, or it is `caller` itself: the expansion stands in), declared when the module has none of that name;
 * false when the declaration fails. */
static bool mem_routine(const mem_target_t *t, anvil_func_t *caller, anvil_op_t op, anvil_func_t **routine)
{
    anvil_module_t *mod = caller->parent;
    const char *name = mod->mem_routines[anvil_mem_op_index(op)];
    *routine = NULL;
    if (!name)
        return true;
    anvil_value_t *symbol = anvil_module_lookup_symbol(mod, name);
    if (symbol) {
        if (symbol->kind != ANVIL_VAL_FUNC || !symbol->data.func || symbol->data.func == caller)
            return true;
        const anvil_type_t *type = symbol->data.func->type;
        if (type->data.func.variadic || type->data.func.num_params != 3)
            return true;
        anvil_type_t **params = type->data.func.params;
        bool second = op == ANVIL_OP_MEM_FILL ? anvil_type_is_integer(params[1]) && params[1]->kind != ANVIL_TYPE_I1 : params[1]->kind == ANVIL_TYPE_PTR;
        bool result = op != ANVIL_OP_MEM_COMPARE || type->data.func.ret->kind == ANVIL_TYPE_I32;
        if (params[0]->kind == ANVIL_TYPE_PTR && second && anvil_type_is_integer(params[2]) &&
            anvil_type_bit_width(params[2]) == anvil_type_bit_width(t->iptr) && result)
            *routine = symbol->data.func;
        return true;
    }
    anvil_type_t *params[] = {t->byte_ptr, op == ANVIL_OP_MEM_FILL ? t->ctx->type_i32 : t->byte_ptr, t->iptr};
    anvil_type_t *type = anvil_type_func(t->ctx, op == ANVIL_OP_MEM_COMPARE ? t->ctx->type_i32 : t->byte_ptr, params, 3, false);
    *routine = type ? anvil_func_declare(mod, name, type) : NULL;
    return *routine != NULL;
}

/* A call of the routine: the pointers and the size as its parameters take them; its result (a compare's), or NULL. */
static anvil_value_t *mem_call(mem_emit_t *e, anvil_func_t *routine, anvil_op_t op, anvil_value_t *dst, anvil_value_t *second,
                               anvil_value_t *size)
{
    anvil_type_t *type = routine->type;
    anvil_type_t **params = type->data.func.params;
    anvil_value_t *args[4] = {routine->value, NULL, NULL, NULL};
    args[1] = anvil_types_equal(dst->type, params[0]) ? dst : mem_unary(e, ANVIL_OP_BITCAST, params[0], dst);
    if (op == ANVIL_OP_MEM_FILL)
        args[2] = mem_resize(e, mem_resize(e, second, e->t->byte), params[1]);
    else
        args[2] = anvil_types_equal(second->type, params[1]) ? second : mem_unary(e, ANVIL_OP_BITCAST, params[1], second);
    args[3] = mem_resize(e, size, params[2]);
    anvil_instr_t *call = mem_put(e, ANVIL_OP_CALL, type->data.func.ret, args, 4);
    if (!call)
        return NULL;
    call->call_cc = type->data.func.cc;
    return call->result;
}

/* Ends `op`'s block at `op`, which goes: the code before it, then `jump`, the expansion's first block, the code
 * after it in `rest` (which also takes the block's edges into the PHIs of its successors), the expansion's blocks
 * appended, and `result` read where `op`'s result was. */
static void mem_commit_split(mem_emit_t *e, anvil_instr_t *op, anvil_instr_t *jump, anvil_block_t *rest, anvil_value_t *result)
{
    anvil_block_t *block = op->parent;
    anvil_block_split_after(block, op, rest);
    /* After the block, in the order they were made, `rest` last; as cold as it. */
    anvil_block_t *anchor = block;
    for (size_t i = 0; i < e->num_blocks; i++) {
        e->blocks[i]->cold = block->cold;
        if (e->blocks[i] == rest)
            continue;
        anvil_func_insert_block_after(e->func, anchor, e->blocks[i]);
        anchor = e->blocks[i];
    }
    anvil_func_insert_block_after(e->func, anchor, rest);
    if (op->result)
        anvil_opt_replace_uses_in_func(e->func, op->result, result);
    anvil_opt_erase_instr(op);
    anvil_block_append_prepared(block, jump);
    anvil_func_invalidate_cfg(e->func);
}

/* Moves the straight-line instructions of `container` before `op`, which goes, `result` read where its result was. */
static void mem_commit_straight(mem_emit_t *e, anvil_instr_t *op, anvil_block_t *container, anvil_value_t *result)
{
    for (anvil_instr_t *instr = container->first, *following; instr; instr = following) {
        following = instr->next;
        anvil_opt_insert_before(op, instr);
    }
    container->first = container->last = NULL;
    if (op->result)
        anvil_opt_replace_uses_in_func(e->func, op->result, result);
    anvil_opt_erase_instr(op);
}

bool anvil_opt_erase_empty_mem_op(anvil_func_t *func, anvil_instr_t *instr)
{
    if (instr->result) {
        anvil_value_t *zero = anvil_opt_make_const_int(func->parent->ctx, instr->result->type, 0);
        if (!zero)
            return false;
        anvil_opt_replace_uses_in_func(func, instr->result, zero);
    }
    anvil_opt_erase_instr(instr);
    return true;
}

static anvil_mem_lowering_t mem_lowering(anvil_ctx_t *ctx, const anvil_mem_request_t *request)
{
    anvil_backend_t *backend = ctx->backend;
    if (backend && backend->ops && backend->ops->mem_lowering)
        return backend->ops->mem_lowering(backend, request);
    return anvil_mem_default_lowering(request);
}

anvil_mem_lowering_t anvil_mem_default_lowering(const anvil_mem_request_t *request)
{
    return request && request->expansion_accesses ? ANVIL_MEM_LOWER_EXPAND : ANVIL_MEM_LOWER_ROUTINE;
}

/* One operation: false on a failure, an allocation's or an internal error the context names (the function then as it
 * was). */
static bool mem_lower_one(const mem_target_t *t, anvil_func_t *func, anvil_instr_t *op)
{
    anvil_ctx_t *ctx = t->ctx;
    anvil_value_t *size = op->operands[ANVIL_MEM_OPERAND_SIZE];
    uint64_t bytes = 0;
    bool constant = mem_constant_size(size, &bytes);
    bool is_volatile = op->memory_access.is_volatile;
    anvil_mem_request_t request = {
        .operation = op->op,
        .constant_size = constant,
        .size = bytes,
        .dst_align = op->memory_access.alignment ? op->memory_access.alignment : 1,
        .src_align = op->source_alignment ? op->source_alignment : 1,
        .equality_only = op->op == ANVIL_OP_MEM_COMPARE && mem_equality_only(func, op->result),
    };
    /* Where accesses must be aligned: the target the ranges' alignment allows, and whether a loop chooses a wider one
     * when it runs (`aligning`); `wide` is the target no alignment restricts. */
    const mem_target_t *wide = t;
    unsigned required = t->aligned_access_bytes;
    size_t align = op->op == ANVIL_OP_MEM_FILL || request.src_align > request.dst_align ? request.dst_align : request.src_align;
    bool aligning = required && align < required;
    mem_target_t aligned;
    if (required) {
        aligned = mem_aligned_target(t, align);
        t = &aligned;
    }
    mem_chunk_t chunks[ANVIL_OPT_MEM_STRAIGHT_ACCESSES];
    unsigned unit = mem_unit(t, op->op);
    bool overlap = !is_volatile && !required;
    unsigned count = constant ? mem_plan_chunks(t, bytes, unit, overlap, chunks, ANVIL_OPT_MEM_STRAIGHT_ACCESSES) : 0;
    if (count <= ANVIL_OPT_MEM_STRAIGHT_ACCESSES)
        request.expansion_accesses = count;
    if (anvil_opt_mem_op_empty(op))
        return anvil_opt_erase_empty_mem_op(func, op);
    /* A volatile operation is always expanded: a routine (the C library's) or a native form promises no access
     * pattern. */
    anvil_mem_lowering_t lowering = is_volatile ? ANVIL_MEM_LOWER_EXPAND : mem_lowering(ctx, &request);
    if (lowering == ANVIL_MEM_LOWER_NATIVE)
        return true;
    anvil_func_t *routine = NULL;
    if (lowering == ANVIL_MEM_LOWER_ROUTINE && !mem_routine(t, func, op->op, &routine))
        return false;

    mem_emit_t e = {.t = t, .func = func, .is_volatile = is_volatile, .loc = op->loc};
    bool straight = !routine && request.expansion_accesses;
    bool ordered = op->op == ANVIL_OP_MEM_COMPARE && !request.equality_only;
    bool split = !routine && (!straight || ordered);
    anvil_block_t *container = anvil_block_prepare(func, NULL);
    e.block = split ? mem_block(&e, "mem.op") : container;
    anvil_block_t *first = e.block;
    anvil_block_t *rest = split ? mem_block(&e, "mem.done") : NULL;
    anvil_instr_t *jump = split ? anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL) : NULL;
    if (!container || (split && (!jump || e.failed))) {
        free(e.blocks);
        return false;
    }
    if (jump) {
        jump->true_block = first;
        jump->loc = op->loc;
    }

    anvil_value_t *dst = mem_byte_pointer(&e, op->operands[ANVIL_MEM_OPERAND_DST]);
    anvil_value_t *second = op->operands[ANVIL_MEM_OPERAND_SRC];
    anvil_value_t *src = op->op == ANVIL_OP_MEM_FILL ? NULL : mem_byte_pointer(&e, second);
    mem_fill_t fill = {.byte = op->op == ANVIL_OP_MEM_FILL ? mem_resize(&e, second, t->byte) : NULL};
    anvil_value_t *result = NULL;
    if (routine) {
        result = mem_call(&e, routine, op->op, dst, op->op == ANVIL_OP_MEM_FILL ? second : src, size);
    } else if (straight && op->op == ANVIL_OP_MEM_COMPARE) {
        result = ordered ? mem_compare_ordered(&e, dst, src, chunks, count, rest) : mem_compare_equal(&e, dst, src, chunks, count);
    } else if (straight) {
        mem_straight(&e, op->op, dst, src, &fill, chunks, count);
    } else {
        anvil_value_t *length = mem_resize(&e, size, t->iptr);
        unsigned step = MEM_LOOP_UNITS * unit, forward_step = step * mem_loop_copies(t, op->op);
        if (op->op == ANVIL_OP_MEM_COMPARE) {
            /* A volatile compare reads each byte once: the byte loop alone, no word read again byte by byte. */
            bool words = !is_volatile && t->word > 1;
            bool split_compare = aligning && !is_volatile;
            anvil_instr_t *phi = mem_phi(&e, rest, ctx->type_i32, split_compare ? 5 : 2);
            if (split_compare)
                mem_compare_aligning(&e, wide, dst, src, length, phi, rest);
            else
                mem_compare_loop(&e, dst, src, length, words, NULL, phi, rest);
            result = phi ? phi->result : NULL;
        } else if (op->op == ANVIL_OP_MEM_MOVE) {
            /* Backward when the destination starts inside the source: dst - src, unsigned, below the size. */
            anvil_value_t *distance = mem_binary(&e, ANVIL_OP_SUB, t->iptr, mem_unary(&e, ANVIL_OP_PTRTOINT, t->iptr, dst),
                                                 mem_unary(&e, ANVIL_OP_PTRTOINT, t->iptr, src));
            anvil_value_t *inside = mem_binary(&e, ANVIL_OP_CMP_ULT, ctx->type_i1, distance, length);
            anvil_block_t *backward = mem_block(&e, "mem.backward"), *forward = mem_block(&e, "mem.forward");
            mem_cond_branch(&e, inside, backward, forward);
            e.block = backward;
            /* From the end: where accesses must be aligned, the end itself must be, unless a constant size keeps it. */
            size_t size_align = constant && bytes ? (size_t)(bytes & (~bytes + 1)) : 1;
            if (required && (aligning || size_align < required))
                mem_backward_aligning(&e, wide, dst, src, length, !aligning, size_align, rest);
            else
                mem_backward_loop(&e, dst, src, length, step, rest);
            e.block = forward;
            if (aligning)
                mem_forward_aligning(&e, wide, op->op, dst, src, NULL, length, rest);
            else
                mem_forward_loop(&e, op->op, dst, src, NULL, length, forward_step, rest);
        } else if (aligning) {
            mem_forward_aligning(&e, wide, op->op, dst, src, &fill, length, rest);
        } else {
            mem_forward_loop(&e, op->op, dst, src, &fill, length, forward_step, rest);
        }
    }
    /* Each expansion with blocks of its own ends every one of them, the last ones branching to `rest`. */
    if (split && e.block != rest)
        mem_defect(&e, "an expansion that does not end at the following block");
    if (op->result && !result)
        mem_defect(&e, "a compare without a result");
    if (e.failed) {
        free(e.blocks);
        return false;
    }
    if (split)
        mem_commit_split(&e, op, jump, rest, result);
    else
        mem_commit_straight(&e, op, container, result);
    free(e.blocks);
    return true;
}

static bool mem_target(anvil_ctx_t *ctx, mem_target_t *t)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    if (!arch)
        return false;
    t->ctx = ctx;
    t->iptr = anvil_address_integer(ctx, false);
    t->distance = anvil_address_integer(ctx, true);
    t->byte = anvil_type_i8(ctx);
    t->byte_ptr = anvil_type_ptr(ctx, t->byte);
    t->word = anvil_opt_mem_scalar_bytes(arch);
    anvil_type_t *vector = anvil_type_vector(ctx, t->byte, MEM_VECTOR_BYTES);
    t->vector = vector && anvil_vector_operation_cost(ctx, ANVIL_OP_LOAD, vector) && anvil_vector_operation_cost(ctx, ANVIL_OP_STORE, vector)
                    ? vector
                    : NULL;
    t->vector_splat = t->vector && anvil_vector_operation_cost(ctx, ANVIL_OP_SPLAT, vector);
    t->big_endian = arch->endian == ANVIL_ENDIAN_BIG;
    t->increment_bytes = arch->address_increments ? arch->address_increment_bytes : 0;
    /* No access is wider than the vector, or the word without one: past the alignment the widest needs, none matters. */
    unsigned widest = t->vector ? MEM_VECTOR_BYTES : t->word;
    t->aligned_access_bytes = arch->aligned_access_bytes ? mem_needed_alignment(widest, arch->aligned_access_bytes) : 0;
    return t->byte_ptr != NULL;
}

static anvil_error_t mem_failure(anvil_ctx_t *ctx)
{
    if (anvil_ctx_get_last_error(ctx) == ANVIL_OK)
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "out of memory lowering block memory operations");
    return anvil_ctx_get_last_error(ctx);
}

anvil_error_t anvil_lower_mem_ops(anvil_module_t *mod)
{
    anvil_ctx_t *ctx = mod->ctx;
    anvil_ctx_clear_error(ctx);
    mem_target_t target;
    bool known = false;
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        size_t count = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                count += anvil_op_is_mem(instr->op);
        if (!count)
            continue;
        anvil_instr_t **ops = NULL;
        if ((!known && !(known = mem_target(ctx, &target))) || !(ops = anvil_ctx_malloc(ctx, count * sizeof(*ops))))
            return mem_failure(ctx);
        size_t n = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                if (anvil_op_is_mem(instr->op))
                    ops[n++] = instr;
        for (size_t i = 0; i < n; i++) {
            if (!mem_lower_one(&target, func, ops[i])) {
                free(ops);
                return mem_failure(ctx);
            }
        }
        free(ops);
    }
    return ANVIL_OK;
}
