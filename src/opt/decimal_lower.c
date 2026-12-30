/*
 * ANVIL - Decimal operations as integer arithmetic.
 *
 * A decimal operation (a call of its run-time routine, anvil_build_decimal_*)
 * on packed fields of 8 bytes at most, which the backend lowers as integers
 * (anvil_backend_ops_t.decimal_lowering), becomes loads of its operands'
 * fields, arithmetic on their digits held four bits each in a 64-bit
 * integer, and stores of the receiver's field, so that the optimizer sees
 * the accesses and the arithmetic (doc/IR.md, "Decimal Arithmetic").
 */

#include "opt_utils.h"

enum {
    NIBBLE = ANVIL_DECIMAL_NIBBLE_BITS,
    BYTE_BITS = 8,
    /* A packed field of 8 bytes, an operand's most here, holds 15 digits beside its sign; a 64-bit integer 16. */
    FIELD_BYTES = sizeof(uint64_t),
    WORD_DIGITS = FIELD_BYTES * BYTE_BITS / NIBBLE,
    FIELD_DIGITS = WORD_DIGITS - 1,
    /* What each digit of an addend takes before the binary add, so that a decimal carry is a binary one. */
    DIGIT_BIAS = 6,
    DIGIT_NINE = 9,
    /* The signs that mean minus, a bit for each sign nibble. */
    MINUS_SIGNS = 1u << ANVIL_DECIMAL_SIGN_MINUS | 1u << ANVIL_DECIMAL_SIGN_MINUS_ALTERNATE,
    NIBBLE_MASK = (1u << NIBBLE) - 1,
    /* anvil_opt_offset_address's instructions: a byte view, the GEP and the typed pointer. */
    OFFSET_ADDRESS_INSTRS = 3
};

/* A one in every digit of a 64-bit integer. */
static uint64_t digit_ones(void)
{
    return anvil_repeated_pattern(1, NIBBLE, WORD_DIGITS * NIBBLE);
}

/* The instructions made for one operation, in a block of their own until they replace it. */
typedef struct {
    anvil_ctx_t *ctx;
    anvil_block_t *block;
    anvil_debug_loc_t loc;
    anvil_type_t *i1;
    anvil_type_t *i8;
    anvil_type_t *i32;
    anvil_type_t *i64;
    bool big_endian;
    bool failed;
} dec_emit_t;

/* An instruction appended to the block; its result (NULL for a store, or on a failure, which `failed` notes). */
static anvil_value_t *dec_put(dec_emit_t *e, anvil_op_t op, anvil_type_t *type, anvil_value_t *const *operands, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (!operands[i])
            e->failed = true;
    if (e->failed)
        return NULL;
    anvil_instr_t *instr = anvil_instr_create(e->ctx, op, type ? type : e->ctx->type_void, NULL);
    if (!instr || !anvil_instr_add_operands(instr, operands, count)) {
        e->failed = true;
        return NULL;
    }
    instr->loc = e->loc;
    anvil_block_append_prepared(e->block, instr);
    return instr->result;
}

static anvil_value_t *dec_unary(dec_emit_t *e, anvil_op_t op, anvil_type_t *type, anvil_value_t *operand)
{
    return dec_put(e, op, type, &operand, 1);
}

static anvil_value_t *dec_binary(dec_emit_t *e, anvil_op_t op, anvil_type_t *type, anvil_value_t *left, anvil_value_t *right)
{
    anvil_value_t *operands[] = {left, right};
    return dec_put(e, op, type, operands, 2);
}

static anvil_value_t *dec_select(dec_emit_t *e, anvil_value_t *condition, anvil_value_t *yes, anvil_value_t *no)
{
    anvil_value_t *operands[] = {condition, yes, no};
    return dec_put(e, ANVIL_OP_SELECT, yes ? yes->type : NULL, operands, 3);
}

static anvil_value_t *dec_const(dec_emit_t *e, anvil_type_t *type, uint64_t value)
{
    anvil_value_t *constant = e->failed      ? NULL
                              : type == e->i1 ? anvil_const_i1(e->ctx, value != 0)
                                              : anvil_opt_make_const_int(e->ctx, type, (int64_t)value);
    if (!constant)
        e->failed = true;
    return constant;
}

static anvil_value_t *dec_word(dec_emit_t *e, uint64_t value)
{
    return dec_const(e, e->i64, value);
}

static anvil_value_t *dec_shift(dec_emit_t *e, anvil_op_t op, anvil_value_t *value, unsigned bits)
{
    return bits ? dec_binary(e, op, e->i64, value, dec_word(e, bits)) : value;
}

/* The low `digits` digits of a 64-bit integer (fewer than WORD_DIGITS). */
static uint64_t digit_mask(unsigned digits)
{
    return ((uint64_t)1 << digits * NIBBLE) - 1;
}

static anvil_type_t *access_type(dec_emit_t *e, unsigned bytes)
{
    anvil_type_t *type = bytes == 1 ? e->i8 : anvil_type_int_of_width(e->ctx, bytes * BYTE_BITS, true);
    if (!type)
        e->failed = true;
    return type;
}

/* The widest access, at most `remaining` bytes, that moves bytes of a big-endian field whole. */
static unsigned access_bytes(const dec_emit_t *e, unsigned remaining)
{
    for (unsigned bytes = FIELD_BYTES; bytes > 1; bytes /= 2)
        if (bytes <= remaining && anvil_opt_bytes_access_whole(e->ctx, bytes, !e->big_endian))
            return bytes;
    return 1;
}

/* The address `offset` bytes past `base` (a pointer or a data global) as a pointer to an integer of `bytes`. */
static anvil_value_t *field_address(dec_emit_t *e, anvil_value_t *base, unsigned offset, unsigned bytes)
{
    anvil_type_t *type = access_type(e, bytes);
    anvil_instr_t *made[OFFSET_ADDRESS_INSTRS];
    size_t count = 0;
    anvil_instr_t *address = e->failed ? NULL : anvil_opt_offset_address(e->ctx, base, offset, type, made, &count);
    if (!address) {
        e->failed = true;
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        made[i]->loc = e->loc;
        anvil_block_append_prepared(e->block, made[i]);
    }
    return address->result;
}

/* The field of `bytes` at `base` as a big-endian integer. */
static anvil_value_t *load_field(dec_emit_t *e, anvil_value_t *base, unsigned bytes)
{
    anvil_value_t *field = NULL;
    for (unsigned at = 0, width; at < bytes; at += width) {
        width = access_bytes(e, bytes - at);
        anvil_type_t *type = access_type(e, width);
        anvil_value_t *part = dec_unary(e, ANVIL_OP_LOAD, type, field_address(e, base, at, width));
        if (width > 1 && !e->big_endian)
            part = dec_unary(e, ANVIL_OP_BSWAP, type, part);
        if (width < FIELD_BYTES)
            part = dec_unary(e, ANVIL_OP_ZEXT, e->i64, part);
        part = dec_shift(e, ANVIL_OP_SHL, part, (bytes - at - width) * BYTE_BITS);
        field = field ? dec_binary(e, ANVIL_OP_OR, e->i64, field, part) : part;
    }
    return field;
}

/* `field` (a big-endian integer) stored as the `bytes` at `base`. */
static void store_field(dec_emit_t *e, anvil_value_t *field, anvil_value_t *base, unsigned bytes)
{
    for (unsigned at = 0, width; at < bytes; at += width) {
        width = access_bytes(e, bytes - at);
        anvil_type_t *type = access_type(e, width);
        anvil_value_t *part = dec_shift(e, ANVIL_OP_SHR, field, (bytes - at - width) * BYTE_BITS);
        if (width < FIELD_BYTES)
            part = dec_unary(e, ANVIL_OP_TRUNC, type, part);
        if (width > 1 && !e->big_endian)
            part = dec_unary(e, ANVIL_OP_BSWAP, type, part);
        anvil_value_t *operands[] = {part, field_address(e, base, at, width)};
        dec_put(e, ANVIL_OP_STORE, NULL, operands, 2);
    }
}

/* An operand loaded: its digits aligned to `scale` (zeros appended) and, an i32 of 0 or 1, whether it is negative
 * (flags in integers rather than i1 values, which a target would materialize at each use). */
typedef struct {
    anvil_value_t *digits;
    anvil_value_t *negative;
} dec_value_t;

static dec_value_t load_operand(dec_emit_t *e, anvil_value_t *base, anvil_decimal_operand_t type, unsigned scale)
{
    anvil_value_t *field = load_field(e, base, anvil_decimal_operand_bytes(type));
    dec_value_t value = {dec_shift(e, ANVIL_OP_SHR, field, NIBBLE), NULL};
    /* An even precision's field begins with a pad nibble. */
    if (type.precision % 2 == 0)
        value.digits = dec_binary(e, ANVIL_OP_AND, e->i64, value.digits, dec_word(e, digit_mask(type.precision)));
    value.digits = dec_shift(e, ANVIL_OP_SHL, value.digits, (scale - type.scale) * NIBBLE);
    if (!type.is_signed) {
        value.negative = dec_const(e, e->i32, 0);
        return value;
    }
    anvil_value_t *sign = dec_binary(e, ANVIL_OP_AND, e->i32, dec_unary(e, ANVIL_OP_TRUNC, e->i32, field), dec_const(e, e->i32, NIBBLE_MASK));
    value.negative = dec_binary(e, ANVIL_OP_AND, e->i32, dec_binary(e, ANVIL_OP_SHR, e->i32, dec_const(e, e->i32, MINUS_SIGNS), sign),
                                dec_const(e, e->i32, 1));
    return value;
}

/* x + y + carry of two 15-digit values, digit by digit: each digit of x takes DIGIT_BIAS first, so that a digit
 * sum of ten or more carries in binary; the bias then leaves every digit that did not carry.  The sum fits the
 * 16 digits of the integer. */
static anvil_value_t *add_digits(dec_emit_t *e, anvil_value_t *x, anvil_value_t *y, anvil_value_t *carry)
{
    anvil_value_t *biased = dec_binary(e, ANVIL_OP_ADD, e->i64, x, dec_word(e, DIGIT_BIAS * digit_ones()));
    anvil_value_t *sum = dec_binary(e, ANVIL_OP_ADD, e->i64, dec_binary(e, ANVIL_OP_ADD, e->i64, biased, y), carry);
    /* The carry into each bit, that into each digit at its lowest bit; above the 16th digit none comes. */
    anvil_value_t *carries = dec_binary(e, ANVIL_OP_XOR, e->i64, dec_binary(e, ANVIL_OP_XOR, e->i64, sum, biased), y);
    anvil_value_t *outgoing = dec_shift(e, ANVIL_OP_SHR, carries, NIBBLE);
    anvil_value_t *kept = dec_binary(e, ANVIL_OP_AND, e->i64, dec_unary(e, ANVIL_OP_NOT, e->i64, outgoing), dec_word(e, digit_ones()));
    anvil_value_t *bias = dec_binary(e, ANVIL_OP_OR, e->i64, dec_shift(e, ANVIL_OP_SHL, kept, 1), dec_shift(e, ANVIL_OP_SHL, kept, 2));
    return dec_binary(e, ANVIL_OP_SUB, e->i64, sum, bias);
}

/* a + b, or a - b where `subtract`, exact: magnitudes of the same sign added, of opposite signs the smaller taken
 * from the larger (its nines' complement and a carry added, the 16th digit, then 1, dropped), the larger's sign
 * kept. */
static dec_value_t add_values(dec_emit_t *e, dec_value_t a, dec_value_t b, bool subtract)
{
    anvil_value_t *b_negative = subtract ? dec_binary(e, ANVIL_OP_XOR, e->i32, b.negative, dec_const(e, e->i32, 1)) : b.negative;
    anvil_value_t *opposite = dec_binary(e, ANVIL_OP_XOR, e->i32, a.negative, b_negative);
    anvil_value_t *differ = dec_binary(e, ANVIL_OP_CMP_NE, e->i1, opposite, dec_const(e, e->i32, 0));
    /* Digits ordered as integers, here below 2^60. */
    anvil_value_t *a_larger = dec_binary(e, ANVIL_OP_CMP_GE, e->i1, a.digits, b.digits);
    anvil_value_t *larger = dec_select(e, a_larger, a.digits, b.digits);
    anvil_value_t *smaller = dec_select(e, a_larger, b.digits, a.digits);
    uint64_t nines = DIGIT_NINE * (digit_ones() >> NIBBLE);
    anvil_value_t *complement = dec_binary(e, ANVIL_OP_SUB, e->i64, dec_word(e, nines), smaller);
    anvil_value_t *addend = dec_select(e, differ, complement, smaller);
    anvil_value_t *carry = dec_unary(e, ANVIL_OP_ZEXT, e->i64, opposite);
    anvil_value_t *sum = add_digits(e, larger, addend, carry);
    anvil_value_t *dropped = dec_shift(e, ANVIL_OP_SHL, carry, FIELD_DIGITS * NIBBLE);
    dec_value_t result = {dec_binary(e, ANVIL_OP_SUB, e->i64, sum, dropped), dec_select(e, a_larger, a.negative, b_negative)};
    return result;
}

/* `value` (`digits` digits at most, at `scale`) stored into the receiver `dst` of type `type`: the digits past its
 * scale dropped, then those past its precision, which the result reports; a zero positive. */
static anvil_value_t *store_value(dec_emit_t *e, dec_value_t value, unsigned digits, unsigned scale, anvil_value_t *dst, anvil_decimal_operand_t type)
{
    unsigned dropped = scale - type.scale;
    anvil_value_t *kept = dec_shift(e, ANVIL_OP_SHR, value.digits, dropped * NIBBLE);
    digits = digits > dropped ? digits - dropped : 0;
    anvil_value_t *overflow = dec_const(e, e->i1, 0);
    if (digits > type.precision) {
        overflow = dec_binary(e, ANVIL_OP_CMP_NE, e->i1, dec_shift(e, ANVIL_OP_SHR, kept, type.precision * NIBBLE), dec_word(e, 0));
        kept = dec_binary(e, ANVIL_OP_AND, e->i64, kept, dec_word(e, digit_mask(type.precision)));
    }
    /* Minus is plus with its low bit set. */
    _Static_assert((ANVIL_DECIMAL_SIGN_MINUS ^ ANVIL_DECIMAL_SIGN_PLUS) == 1, "the signs differ in their low bit");
    anvil_value_t *sign = dec_word(e, ANVIL_DECIMAL_SIGN_UNSIGNED);
    if (type.is_signed) {
        anvil_value_t *zero = dec_binary(e, ANVIL_OP_CMP_EQ, e->i1, kept, dec_word(e, 0));
        anvil_value_t *negative = dec_select(e, zero, dec_const(e, e->i32, 0), value.negative);
        sign = dec_binary(e, ANVIL_OP_OR, e->i64, dec_unary(e, ANVIL_OP_ZEXT, e->i64, negative), dec_word(e, ANVIL_DECIMAL_SIGN_PLUS));
    }
    store_field(e, dec_binary(e, ANVIL_OP_OR, e->i64, dec_shift(e, ANVIL_OP_SHL, kept, NIBBLE), sign), dst, anvil_decimal_operand_bytes(type));
    return dec_unary(e, ANVIL_OP_ZEXT, e->i32, overflow);
}

/* -1, 0 or 1 as a is less than, equal to or greater than b: each as a signed integer of its digits (both below
 * 2^60), a negative zero zero. */
static anvil_value_t *compare_values(dec_emit_t *e, dec_value_t a, dec_value_t b)
{
    anvil_value_t *keys[2];
    dec_value_t values[] = {a, b};
    for (int i = 0; i < 2; i++)
        keys[i] = dec_select(e, dec_binary(e, ANVIL_OP_CMP_NE, e->i1, values[i].negative, dec_const(e, e->i32, 0)),
                             dec_binary(e, ANVIL_OP_SUB, e->i64, dec_word(e, 0), values[i].digits), values[i].digits);
    /* (a > b) - (a < b): a test of it against zero folds into the compare of the keys (const_fold.c). */
    anvil_value_t *greater = dec_unary(e, ANVIL_OP_ZEXT, e->i32, dec_binary(e, ANVIL_OP_CMP_GT, e->i1, keys[0], keys[1]));
    anvil_value_t *less = dec_unary(e, ANVIL_OP_ZEXT, e->i32, dec_binary(e, ANVIL_OP_CMP_LT, e->i1, keys[0], keys[1]));
    return dec_binary(e, ANVIL_OP_SUB, e->i32, greater, less);
}

static unsigned larger(unsigned a, unsigned b)
{
    return a > b ? a : b;
}

static bool packed_field(anvil_decimal_operand_t type)
{
    return type.encoding == ANVIL_DECIMAL_PACKED && type.precision >= 1 && type.precision <= FIELD_DIGITS && type.scale <= type.precision;
}

/* The digits of `type` aligned to `scale` (not below its own). */
static unsigned aligned_digits(anvil_decimal_operand_t type, unsigned scale)
{
    return type.precision + scale - type.scale;
}

/* The scale an operation of `request` works at, when the expansion takes it: packed fields, the digits of the
 * operands aligned to it fit 15 digits (the sum's carry the 16th) for the arithmetic and a comparison, 16 for a
 * move. */
static bool integer_shape(const anvil_decimal_request_t *request, unsigned *scale)
{
    const anvil_decimal_operand_t *ops = request->operands;
    for (unsigned i = 0; i < request->count; i++)
        if (!packed_field(ops[i]))
            return false;
    switch (request->routine) {
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB:
        *scale = larger(ops[0].scale, larger(ops[1].scale, ops[2].scale));
        return aligned_digits(ops[1], *scale) <= FIELD_DIGITS && aligned_digits(ops[2], *scale) <= FIELD_DIGITS;
    case ANVIL_DECIMAL_COMPARE:
        *scale = larger(ops[0].scale, ops[1].scale);
        return aligned_digits(ops[0], *scale) <= FIELD_DIGITS && aligned_digits(ops[1], *scale) <= FIELD_DIGITS;
    case ANVIL_DECIMAL_MOVE:
        *scale = larger(ops[0].scale, ops[1].scale);
        return aligned_digits(ops[1], *scale) <= WORD_DIGITS;
    default:
        return false;
    }
}

/* The result of `call` (of `request`'s shape, at `scale`) made in `e`'s block. */
static anvil_value_t *expand(dec_emit_t *e, const anvil_instr_t *call, const anvil_decimal_request_t *request, unsigned scale)
{
    const anvil_decimal_operand_t *ops = request->operands;
    anvil_value_t *pointers[ANVIL_DECIMAL_MAX_OPERANDS];
    for (unsigned i = 0; i < request->count; i++)
        pointers[i] = call->operands[1 + 2 * i];
    switch (request->routine) {
    case ANVIL_DECIMAL_ADD:
    case ANVIL_DECIMAL_SUB: {
        dec_value_t a = load_operand(e, pointers[1], ops[1], scale);
        dec_value_t b = load_operand(e, pointers[2], ops[2], scale);
        unsigned digits = larger(aligned_digits(ops[1], scale), aligned_digits(ops[2], scale)) + 1;
        return store_value(e, add_values(e, a, b, request->routine == ANVIL_DECIMAL_SUB), digits, scale, pointers[0], ops[0]);
    }
    case ANVIL_DECIMAL_COMPARE:
        return compare_values(e, load_operand(e, pointers[0], ops[0], scale), load_operand(e, pointers[1], ops[1], scale));
    case ANVIL_DECIMAL_MOVE:
        return store_value(e, load_operand(e, pointers[1], ops[1], scale), aligned_digits(ops[1], scale), scale, pointers[0], ops[0]);
    default:
        return NULL;
    }
}

/* `call`, a decimal operation the backend lowers as integers, replaced by its expansion; false when an allocation
 * failed (the call then as it was). */
static bool lower_call(anvil_ctx_t *ctx, anvil_func_t *func, anvil_instr_t *call, const anvil_decimal_request_t *request, unsigned scale)
{
    anvil_type_t *i8 = anvil_type_i8(ctx);
    dec_emit_t e = {
        .ctx = ctx,
        .block = anvil_block_prepare(func, NULL),
        .loc = call->loc,
        .i1 = anvil_type_i1(ctx),
        .i8 = i8,
        .i32 = anvil_type_i32(ctx),
        .i64 = anvil_type_i64(ctx),
        .big_endian = anvil_ctx_get_arch_info(ctx)->endian == ANVIL_ENDIAN_BIG,
    };
    e.failed = !e.block || !e.i1 || !e.i8 || !e.i32 || !e.i64;
    anvil_value_t *result = e.failed ? NULL : expand(&e, call, request, scale);
    if (e.failed || !result)
        return false;
    for (anvil_instr_t *instr = e.block->first, *following; instr; instr = following) {
        following = instr->next;
        anvil_opt_insert_before(call, instr);
    }
    e.block->first = e.block->last = NULL;
    anvil_opt_replace_uses_in_func(func, call->result, result);
    anvil_opt_erase_instr(call);
    return true;
}

anvil_error_t anvil_lower_decimal_ops(anvil_module_t *mod)
{
    anvil_ctx_t *ctx = mod->ctx;
    anvil_backend_t *backend = ctx->backend;
    for (anvil_func_t *func = mod->funcs; func; func = func->next)
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first, *following; instr; instr = following) {
                following = instr->next;
                const anvil_value_t *called = instr->op == ANVIL_OP_CALL && instr->num_operands ? instr->operands[0] : NULL;
                anvil_decimal_request_t request = {
                    .routine = called && called->kind == ANVIL_VAL_FUNC ? anvil_decimal_routine_of(called->name) : ANVIL_DECIMAL_ROUTINES,
                };
                unsigned scale;
                if (request.routine == ANVIL_DECIMAL_ROUTINES || !anvil_decimal_call_operands(instr, request.routine, request.operands))
                    continue;
                request.count = anvil_decimal_operand_count(request.routine);
                if (!integer_shape(&request, &scale) || backend->ops->decimal_lowering(backend, &request) != ANVIL_DECIMAL_LOWER_INTEGERS)
                    continue;
                if (!lower_call(ctx, func, instr, &request, scale)) {
                    anvil_set_error(ctx, ANVIL_ERR_NOMEM, "out of memory lowering a decimal operation");
                    return ANVIL_ERR_NOMEM;
                }
            }
    return ANVIL_OK;
}
