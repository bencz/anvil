#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static bool narrow_case(int value, bool modulo)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "signed_narrow");
    anvil_type_t *type = anvil_type_i8(ctx);
    anvil_type_t *function_type = anvil_type_func(ctx, type, NULL, 0, false);
    anvil_func_t *function = anvil_func_create(module, "calculate", function_type, ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *left = anvil_const_i8(ctx, (int8_t)value);
    anvil_value_t *right = anvil_const_i8(ctx, 8);
    anvil_value_t *result = modulo ? anvil_build_smod(ctx, left, right, "remainder") : anvil_build_sdiv(ctx, left, right, "quotient");
    anvil_build_ret(ctx, result);
    bool valid = anvil_pass_strength_reduce(function) == ANVIL_PASS_RUN_CHANGED;
    valid &= anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED;
    result = function->entry->last->operands[0];
    int expected = modulo ? value % 8 : value / 8;
    valid &= result->kind == ANVIL_VAL_CONST_INT && result->data.i == expected;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool allocation_failures(bool modulo)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 80 && !completed; allowance++)
    {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "signed_failure");
        anvil_type_t *type = anvil_type_i64(ctx);
        anvil_type_t *function_type = anvil_type_func(ctx, type, &type, 1, false);
        anvil_func_t *function = anvil_func_create(module, "calculate", function_type, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *left = anvil_func_get_param(function, 0);
        anvil_value_t *right = anvil_const_i64(ctx, 1024);
        anvil_value_t *result = modulo ? anvil_build_smod(ctx, left, right, "remainder") : anvil_build_sdiv(ctx, left, right, "quotient");
        anvil_build_ret(ctx, result);

        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t status = anvil_pass_strength_reduce(function);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = { 0 };
        bool valid = anvil_func_verify(function, error, sizeof(error));
        if (status == ANVIL_PASS_RUN_ERROR)
            valid &= result->data.instr->op == (modulo ? ANVIL_OP_SMOD : ANVIL_OP_SDIV);
        else
            completed = status == ANVIL_PASS_RUN_CHANGED;

        if (!valid)
            fprintf(stderr, "allocation failure: allowance=%zu modulo=%u status=%d error=%s\n", allowance, modulo, status, error);

        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
        if (!valid)
            return false;
    }

    if (!completed)
        fprintf(stderr, "allocation test did not reach successful completion: modulo=%u\n", modulo);

    return completed;
}

/* x / 7 and x % 7 through the reciprocal with each allocation failing in
 * turn (the remainders' index, the steps, their constants): the function
 * stays verifiable, a division the pass did not rewrite stays a division,
 * and with enough allocations both are rewritten. */
static bool reciprocal_allocation_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 80 && !completed; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "reciprocal_failure");
        anvil_type_t *type = anvil_type_i64(ctx);
        anvil_func_t *function = anvil_func_create(module, "calculate", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *x = anvil_func_get_param(function, 0), *seven = anvil_const_i64(ctx, 7);
        anvil_value_t *quotient = anvil_build_sdiv(ctx, x, seven, "quotient");
        anvil_value_t *remainder = anvil_build_smod(ctx, x, seven, "remainder");
        anvil_build_ret(ctx, anvil_build_add(ctx, quotient, remainder, "both"));
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t status = anvil_pass_strength_reduce(function);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        bool valid = anvil_func_verify(function, error, sizeof(error));
        anvil_op_t quotient_op = quotient->data.instr->op, remainder_op = remainder->data.instr->op;
        if (status == ANVIL_PASS_RUN_ERROR)
            valid &= quotient_op == ANVIL_OP_SDIV || quotient_op == ANVIL_OP_ADD;
        else
            completed = status == ANVIL_PASS_RUN_CHANGED && quotient_op != ANVIL_OP_SDIV && remainder_op == ANVIL_OP_SUB;
        if (!valid)
            fprintf(stderr, "reciprocal allocation failure: allowance=%zu status=%d error=%s\n", allowance, status, error);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
        if (!valid)
            return false;
    }
    if (!completed)
        fprintf(stderr, "reciprocal allocation test did not reach successful completion\n");
    return completed;
}

/* (x op1 c1) op2 c2 folds to x +- c: for every x of an 8-bit type the
 * folded form gives the same value modulo 256; constants that cancel leave
 * x itself; no-wrap survives only when both had it and the combined
 * constant fits the type. */
static bool chain_case(anvil_arch_t arch, bool is_signed, bool first_sub, int c1, bool second_sub, int c2, bool no_wrap)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "constant_chain");
    anvil_type_t *type = is_signed ? anvil_type_i8(ctx) : anvil_type_u8(ctx);
    anvil_func_t *function = anvil_func_create(module, "chain", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *x = anvil_func_get_param(function, 0);
    anvil_value_t *first_constant = is_signed ? anvil_const_i8(ctx, (int8_t)c1) : anvil_const_u8(ctx, (uint8_t)c1);
    anvil_value_t *second_constant = is_signed ? anvil_const_i8(ctx, (int8_t)c2) : anvil_const_u8(ctx, (uint8_t)c2);
    anvil_value_t *first = first_sub ? anvil_build_sub(ctx, x, first_constant, "first") : anvil_build_add(ctx, x, first_constant, "first");
    anvil_set_no_wrap(first, no_wrap);
    anvil_value_t *second = second_sub ? anvil_build_sub(ctx, first, second_constant, "second") : anvil_build_add(ctx, first, second_constant, "second");
    anvil_set_no_wrap(second, no_wrap);
    anvil_build_ret(ctx, second);
    bool valid = anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED;
    const anvil_value_t *result = function->entry->last->operands[0];
    int v1 = (int)(is_signed ? (int8_t)c1 : (uint8_t)c1), v2 = (int)(is_signed ? (int8_t)c2 : (uint8_t)c2);
    int total = (first_sub ? -v1 : v1) + (second_sub ? -v2 : v2);
    if (result == x)
    {
        valid &= (total & 0xff) == 0;
    }
    else
    {
        const anvil_instr_t *folded = result->kind == ANVIL_VAL_INSTR ? result->data.instr : NULL;
        valid &= folded && folded->operands[0] == x && folded->operands[1]->kind == ANVIL_VAL_CONST_INT &&
                 (folded->op == ANVIL_OP_ADD || folded->op == ANVIL_OP_SUB);
        if (valid)
        {
            int constant = (int)(folded->operands[1]->data.i & 0xff);
            for (int value = 0; value < 256; value++)
                valid &= ((value + (folded->op == ANVIL_OP_SUB ? -constant : constant)) & 0xff) == ((value + total) & 0xff);
            int magnitude = total < 0 ? -total : total;
            bool fits = magnitude <= (is_signed ? 127 : 255);
            /* With a zero constant the identity leaves one operation, its flag kept. */
            valid &= v1 && v2 ? folded->no_wrap == (no_wrap && fits) : !folded->no_wrap || no_wrap;
        }
    }
    char error[256] = { 0 };
    valid &= anvil_func_verify(function, error, sizeof(error));
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool constant_chains(void)
{
    static const int constants[] = { 0, 1, 3, 5, 100, 127, 128, 200, 255 };
    const size_t count = sizeof(constants) / sizeof(constants[0]);
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
        for (int mode = 0; mode < 32; mode++)
            for (size_t a = 0; a < count; a++)
                for (size_t b = 0; b < count; b++)
                {
                    if (arch != ANVIL_ARCH_X86_64 && (a != 2 || b != 2))
                        continue;
                    if (!chain_case(arch, mode & 1, (mode >> 1) & 1, constants[a], (mode >> 2) & 1, constants[b], (mode >> 3) & 1))
                    {
                        fprintf(stderr, "constant chain failed: arch=%d mode=%d c1=%d c2=%d\n", (int)arch, mode, constants[a], constants[b]);
                        return false;
                    }
                }
    return true;
}

/* `value` computed for x = `input`, `bits` wide: x, a constant, or
 * shifts and masks by constants of values computed so; false otherwise. */
static bool shift_value(const anvil_value_t *value, const anvil_value_t *x, unsigned bits, uint64_t input, uint64_t *out)
{
    uint64_t mask = bits == 64 ? ~0ull : (1ull << bits) - 1;
    if (value == x) {
        *out = input & mask;
        return true;
    }
    if (value->kind == ANVIL_VAL_CONST_INT) {
        *out = (uint64_t)value->data.i & mask;
        return true;
    }
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (instr && instr->op == ANVIL_OP_BITCAST && instr->num_operands == 1)
        return shift_value(instr->operands[0], x, bits, input, out);
    uint64_t a, b;
    if (!instr || instr->num_operands != 2 || !shift_value(instr->operands[0], x, bits, input, &a) || !shift_value(instr->operands[1], x, bits, input, &b))
        return false;
    uint64_t sign = 1ull << (bits - 1);
    switch (instr->op) {
    case ANVIL_OP_AND:
        *out = a & b;
        return true;
    case ANVIL_OP_SHL:
        *out = b < bits ? (a << b) & mask : 0;
        return b < bits;
    case ANVIL_OP_SHR:
        *out = a >> b;
        return b < bits;
    case ANVIL_OP_SAR:
        *out = (a & sign) ? ((a >> b) | ~(mask >> b)) & mask : a >> b;
        return b < bits;
    default:
        return false;
    }
}

static anvil_value_t *int_constant(anvil_ctx_t *ctx, unsigned bits, bool is_signed, uint64_t value)
{
    if (bits == 8)
        return is_signed ? anvil_const_i8(ctx, (int8_t)value) : anvil_const_u8(ctx, (uint8_t)value);
    if (bits == 32)
        return is_signed ? anvil_const_i32(ctx, (int32_t)value) : anvil_const_u32(ctx, (uint32_t)value);
    return is_signed ? anvil_const_i64(ctx, (int64_t)value) : anvil_const_u64(ctx, value);
}

static anvil_type_t *int_type(anvil_ctx_t *ctx, unsigned bits, bool is_signed)
{
    if (bits == 8)
        return is_signed ? anvil_type_i8(ctx) : anvil_type_u8(ctx);
    if (bits == 32)
        return is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
    return is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx);
}

/* Inputs of the 32- and 64-bit shift cases (8 bits take every value). */
static const uint64_t shift_samples[] = { 0, 1, 0x80, 0xff, 0x7f, 0x5a, 0x8000000000000001ull, 0xfedcba9876543210ull, 0x80000000ull, 0x7fffffffull };
#define SHIFT_SAMPLES (sizeof(shift_samples) / sizeof(shift_samples[0]))

/* The value under `value`, through a bitcast. */
static const anvil_value_t *uncast(const anvil_value_t *value)
{
    while (value && value->kind == ANVIL_VAL_INSTR && value->data.instr->op == ANVIL_OP_BITCAST)
        value = value->data.instr->operands[0];
    return value;
}

/* first(x, a) then second(_, b), the shifts by constants, folds to the
 * one shift by their sum (capped for arithmetic ones, zero past the width
 * for the others) or to the mask of the bits a shift back keeps; another
 * mix stays two shifts.  With `cast`, the second shift reads a bitcast of
 * the first to the other signedness.  Every result computes the chain's
 * value. */
static bool shift_chain_case(anvil_arch_t arch, unsigned bits, bool is_signed, anvil_op_t first, unsigned a, anvil_op_t second, unsigned b, bool cast)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "shift_chain");
    anvil_type_t *type = int_type(ctx, bits, is_signed), *other = int_type(ctx, bits, !is_signed);
    anvil_type_t *result_type = cast ? other : type;
    anvil_func_t *function = anvil_func_create(module, "chain", anvil_type_func(ctx, result_type, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *x = anvil_func_get_param(function, 0);
    anvil_value_t *count_a = int_constant(ctx, bits, is_signed, a), *count_b = int_constant(ctx, bits, is_signed, b);
    anvil_value_t *inner = first == ANVIL_OP_SHL ? anvil_build_shl(ctx, x, count_a, "inner") : first == ANVIL_OP_SHR ? anvil_build_shr(ctx, x, count_a, "inner")
                                                                                                                       : anvil_build_sar(ctx, x, count_a, "inner");
    if (cast)
        inner = anvil_build_bitcast(ctx, inner, other, "cast");
    anvil_value_t *outer = second == ANVIL_OP_SHL ? anvil_build_shl(ctx, inner, count_b, "outer") : second == ANVIL_OP_SHR ? anvil_build_shr(ctx, inner, count_b, "outer")
                                                                                                                              : anvil_build_sar(ctx, inner, count_b, "outer");
    anvil_build_ret(ctx, outer);
    uint64_t expected[256];
    size_t inputs = bits == 8 ? 256 : SHIFT_SAMPLES;
    bool valid = true;
    for (size_t i = 0; i < inputs; i++)
        valid &= shift_value(outer, x, bits, bits == 8 ? i : shift_samples[i], &expected[i]);
    while (anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED)
        ;
    const anvil_value_t *result = function->entry->last->operands[0];
    for (size_t i = 0; i < inputs && valid; i++) {
        uint64_t got;
        valid = shift_value(result, x, bits, bits == 8 ? i : shift_samples[i], &got) && got == expected[i];
    }
    bool same = first == second, back = a == b && (second == ANVIL_OP_SHL ? first != ANVIL_OP_SHL : second == ANVIL_OP_SHR && first == ANVIL_OP_SHL);
    const anvil_instr_t *folded = result->kind == ANVIL_VAL_INSTR ? result->data.instr : NULL;
    if (same && second != ANVIL_OP_SAR && a + b >= bits)
        valid &= result->kind == ANVIL_VAL_CONST_INT && result->data.i == 0;
    else if (same || back)
        valid &= folded && uncast(folded->operands[0]) == x && folded->op == (back ? ANVIL_OP_AND : second);
    else
        valid &= folded && uncast(folded->operands[0]) != x;
    valid &= anvil_func_verify(function, NULL, 0);
    if (!valid)
        fprintf(stderr, "shift chain failed: arch=%d bits=%u signed=%d first=%d a=%u second=%d b=%u cast=%d\n", (int)arch, bits, is_signed, (int)first, a,
                (int)second, b, cast);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

typedef enum { MASKED_ALONE, MASKED_RIGHT_SHARED, MASKED_AND_SHARED, MASKED_CAST_SHARED } masked_sharing_t;

/* ((x right a) & m) << b, by SHR or SAR, at 8 bits for every input or at
 * 32 and 64 for the samples, the left shift of the AND or of its bitcast
 * to the other signedness (`cast`): the AND of x (a == b) or of one shift
 * of x (otherwise), computing the same value; where the right shift, the
 * AND or the bitcast has another reader, a != b keeps the left shift. */
static bool masked_shift_case(unsigned bits, bool arithmetic, unsigned a, unsigned b, uint64_t m, masked_sharing_t sharing, bool cast)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "masked_shift");
    anvil_type_t *type = int_type(ctx, bits, arithmetic);
    anvil_type_t *shifted = cast ? int_type(ctx, bits, !arithmetic) : type;
    anvil_func_t *function = anvil_func_create(module, "masked", anvil_type_func(ctx, shifted, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *x = anvil_func_get_param(function, 0);
    anvil_value_t *count = int_constant(ctx, bits, arithmetic, a);
    anvil_value_t *right = arithmetic ? anvil_build_sar(ctx, x, count, "right") : anvil_build_shr(ctx, x, count, "right");
    anvil_value_t *masked = anvil_build_and(ctx, right, int_constant(ctx, bits, arithmetic, m), "masked");
    anvil_value_t *operand = cast ? anvil_build_bitcast(ctx, masked, shifted, "operand") : masked;
    anvil_value_t *left = anvil_build_shl(ctx, operand, int_constant(ctx, bits, arithmetic != cast, b), "left");
    anvil_value_t *other = sharing == MASKED_RIGHT_SHARED ? right : sharing == MASKED_CAST_SHARED ? operand : masked;
    if (sharing != MASKED_ALONE && cast && sharing != MASKED_CAST_SHARED)
        other = anvil_build_bitcast(ctx, other, shifted, "other");
    anvil_build_ret(ctx, sharing != MASKED_ALONE ? anvil_build_xor(ctx, left, other, "shared") : left);
    size_t inputs = bits == 8 ? 256 : SHIFT_SAMPLES;
    uint64_t expected[256];
    bool valid = true, zero = true;
    for (size_t i = 0; i < inputs; i++) {
        valid &= shift_value(left, x, bits, bits == 8 ? i : shift_samples[i], &expected[i]);
        zero &= expected[i] == 0;
    }
    while (anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED)
        ;
    valid &= anvil_pass_dce(function) != ANVIL_PASS_RUN_ERROR;
    const anvil_value_t *result = function->entry->last->operands[0];
    const anvil_value_t *folded = result;
    if (sharing != MASKED_ALONE) {
        /* The XOR goes only where the masked value is 0. */
        bool reader = result->kind == ANVIL_VAL_INSTR && result->data.instr->op == ANVIL_OP_XOR;
        if (!reader) {
            if (!zero)
                fprintf(stderr, "masked shift failed: bits=%u sar=%d a=%u b=%u m=%#llx sharing=%d cast=%d: no XOR\n", bits, arithmetic, a, b,
                        (unsigned long long)m, (int)sharing, cast);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
            return zero;
        }
        folded = result->data.instr->operands[0];
    }
    for (size_t i = 0; i < inputs && valid; i++) {
        uint64_t got;
        valid = shift_value(folded, x, bits, bits == 8 ? i : shift_samples[i], &got) && got == expected[i];
    }
    size_t operations = 0;
    for (const anvil_instr_t *instr = function->entry->first; instr; instr = instr->next)
        operations += instr->op != ANVIL_OP_RET && instr->op != ANVIL_OP_BITCAST && instr->result;
    /* Other folds may act first (an AND that keeps every bit left is
     * dropped), so the counts are bounds: one AND, or a shift and an AND,
     * alone; the left shift stays where the counts differ and another
     * reader keeps the right shift, the AND or the bitcast. */
    const anvil_instr_t *instr = folded->kind == ANVIL_VAL_INSTR ? folded->data.instr : NULL;
    if (sharing != MASKED_ALONE && a != b)
        valid &= instr && instr->op == ANVIL_OP_SHL && operations <= 4;
    else
        valid &= operations <= (sharing != MASKED_ALONE ? 4u : a == b ? 1u : 2u);
    valid &= anvil_func_verify(function, NULL, 0);
    if (!valid)
        fprintf(stderr, "masked shift failed: bits=%u sar=%d a=%u b=%u m=%#llx sharing=%d cast=%d\n", bits, arithmetic, a, b, (unsigned long long)m, (int)sharing,
                cast);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool masked_shifts(void)
{
    static const uint64_t masks[] = { 0x0f, 0xf0, 0x5a, 0xff, 0x81 };
    /* At 64 bits a mask reaching the fill bits of the arithmetic shift. */
    static const uint64_t wide_masks[] = { 0xff, 0x7ffff, 0x80000001u, UINT64_C(0x07ffffffffffffff), UINT64_C(0x8000000000000001) };
    static const unsigned wide_counts[] = { 1, 5, 17, 31, 63 };
    bool valid = true;
    for (int arithmetic = 0; arithmetic < 2; arithmetic++)
        for (int cast = 0; cast < 2; cast++)
            for (int sharing = MASKED_ALONE; sharing <= MASKED_CAST_SHARED; sharing++) {
                if (sharing == MASKED_CAST_SHARED && !cast)
                    continue;
                for (unsigned a = 1; a < 8; a++)
                    for (unsigned b = 1; b < 8; b++)
                        for (size_t m = 0; m < sizeof(masks) / sizeof(masks[0]); m++)
                            valid &= masked_shift_case(8, arithmetic, a, b, masks[m], (masked_sharing_t)sharing, cast);
                for (unsigned bits = 32; bits <= 64; bits += 32)
                    for (size_t a = 0; a < sizeof(wide_counts) / sizeof(wide_counts[0]); a++)
                        for (size_t b = 0; b < sizeof(wide_counts) / sizeof(wide_counts[0]); b++)
                            for (size_t m = 0; m < sizeof(wide_masks) / sizeof(wide_masks[0]); m++)
                                if (wide_counts[a] < bits && wide_counts[b] < bits)
                                    valid &= masked_shift_case(bits, arithmetic, wide_counts[a], wide_counts[b], wide_masks[m], (masked_sharing_t)sharing, cast);
            }
    return valid;
}

/* (x << 3) << 2, (x >> 4) << 4, ((x >> 4) & 15) << 2 and, through a
 * bitcast to i32, ((x >> 3) & 7) << 6, with every allocation failing in
 * turn: verifiable IR, an error or every fold, and the folds once enough
 * succeed. */
static bool shift_chain_allocation_failures(void)
{
    bool completed = false, valid = true;
    for (size_t allowance = 0; allowance < 200 && !completed; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "shift_failure");
        anvil_type_t *type = anvil_type_u32(ctx);
        anvil_func_t *function = anvil_func_create(module, "chain", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *x = anvil_func_get_param(function, 0);
        anvil_value_t *sum = anvil_build_shl(ctx, anvil_build_shl(ctx, x, anvil_const_u32(ctx, 3), "a"), anvil_const_u32(ctx, 2), "b");
        anvil_value_t *mask = anvil_build_shl(ctx, anvil_build_shr(ctx, x, anvil_const_u32(ctx, 4), "c"), anvil_const_u32(ctx, 4), "d");
        anvil_value_t *field = anvil_build_and(ctx, anvil_build_shr(ctx, x, anvil_const_u32(ctx, 4), "e"), anvil_const_u32(ctx, 15), "f");
        anvil_value_t *moved = anvil_build_shl(ctx, field, anvil_const_u32(ctx, 2), "g");
        anvil_value_t *other_field = anvil_build_and(ctx, anvil_build_shr(ctx, x, anvil_const_u32(ctx, 3), "k"), anvil_const_u32(ctx, 7), "l");
        anvil_value_t *signed_field = anvil_build_bitcast(ctx, other_field, anvil_type_i32(ctx), "h");
        anvil_value_t *signed_moved = anvil_build_bitcast(ctx, anvil_build_shl(ctx, signed_field, anvil_const_i32(ctx, 6), "i"), type, "j");
        anvil_value_t *fields = anvil_build_xor(ctx, moved, signed_moved, "fields");
        anvil_build_ret(ctx, anvil_build_xor(ctx, anvil_build_xor(ctx, sum, mask, "both"), fields, "all"));
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t status = anvil_pass_const_fold(function);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        valid &= anvil_func_verify(function, NULL, 0);
        size_t masked_left = 0;
        for (const anvil_instr_t *instr = function->entry->first; instr; instr = instr->next)
            masked_left += instr->op == ANVIL_OP_SHL && uncast(instr->operands[0])->kind == ANVIL_VAL_INSTR &&
                           uncast(instr->operands[0])->data.instr->op == ANVIL_OP_AND;
        valid &= status == ANVIL_PASS_RUN_ERROR || masked_left == 0;
        completed = status == ANVIL_PASS_RUN_CHANGED;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    if (!valid || !completed)
        fprintf(stderr, "shift chain allocation failures: valid=%d completed=%d\n", valid, completed);
    return valid && completed;
}

/* (x >> 3) << 3 where x >> 3 is also returned stays a shift back: a mask
 * beside the shift would be one more operation. */
static bool shared_shift_back(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "shared");
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = {u64, anvil_type_ptr(ctx, u64)};
    anvil_func_t *function = anvil_func_create(module, "shared", anvil_type_func(ctx, u64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *rounds = anvil_build_shr(ctx, anvil_func_get_param(function, 0), anvil_const_u64(ctx, 3), "rounds");
    anvil_value_t *back = anvil_build_shl(ctx, rounds, anvil_const_u64(ctx, 3), "back");
    anvil_build_store(ctx, back, anvil_func_get_param(function, 1));
    anvil_build_ret(ctx, rounds);
    while (anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED)
        ;
    const anvil_instr_t *stored = back->data.instr;
    bool valid = stored->op == ANVIL_OP_SHL && stored->operands[0] == rounds && anvil_func_verify(function, NULL, 0);
    if (!valid)
        fprintf(stderr, "shared shift back: op %d\n", (int)stored->op);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool shift_chains(void)
{
    static const anvil_op_t shifts[] = { ANVIL_OP_SHL, ANVIL_OP_SHR, ANVIL_OP_SAR };
    static const unsigned wide_counts[] = { 1, 4, 16, 31, 33, 63 };
    bool valid = true;
    for (int is_signed = 0; is_signed < 2; is_signed++)
        for (size_t f = 0; f < 3; f++)
            for (size_t s = 0; s < 3; s++) {
                for (unsigned a = 1; a < 8; a++)
                    for (unsigned b = 1; b < 8; b++)
                        valid &= shift_chain_case(ANVIL_ARCH_X86_64, 8, is_signed, shifts[f], a, shifts[s], b, false) &&
                                 shift_chain_case(ANVIL_ARCH_X86_64, 8, is_signed, shifts[f], a, shifts[s], b, true);
                for (size_t a = 0; a < 6; a++)
                    for (size_t b = 0; b < 6; b++) {
                        if (wide_counts[a] < 32 && wide_counts[b] < 32)
                            valid &= shift_chain_case(ANVIL_ARCH_X86_64, 32, is_signed, shifts[f], wide_counts[a], shifts[s], wide_counts[b], false);
                        valid &= shift_chain_case(ANVIL_ARCH_X86_64, 64, is_signed, shifts[f], wide_counts[a], shifts[s], wide_counts[b], a == b);
                    }
            }
    for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++)
        valid &= shift_chain_case(arch, 32, false, ANVIL_OP_SHR, 4, ANVIL_OP_SHL, 4, false) && shift_chain_case(arch, 32, false, ANVIL_OP_SHL, 4, ANVIL_OP_SHL, 1, false);
    return valid && shift_chain_allocation_failures() && masked_shifts() && shared_shift_back();
}

/* The value an integer cast gives `value` (`from` bits wide) at `to` bits. */
static uint64_t cast_value(anvil_op_t op, unsigned from, unsigned to, uint64_t value)
{
    uint64_t from_mask = from == 64 ? UINT64_MAX : (UINT64_C(1) << from) - 1, to_mask = to == 64 ? UINT64_MAX : (UINT64_C(1) << to) - 1;
    value &= from_mask;
    if (op == ANVIL_OP_SEXT && from < 64 && (value >> (from - 1)) & 1)
        value |= ~from_mask;
    return value & to_mask;
}

/* outer(inner(x)) for every pair of integer casts (an extension widens, a
 * truncation narrows) and every signedness of the middle and result types:
 * constant folding leaves one cast or x itself, computing the same value. */
static bool cast_chains(void)
{
    static const unsigned widths[] = { 8, 16, 32, 64 };
    static const anvil_op_t ops[] = { ANVIL_OP_SEXT, ANVIL_OP_ZEXT, ANVIL_OP_TRUNC };
    static const uint64_t samples[] = { 0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, UINT64_MAX, 0x123456789abcdef0 };
    for (size_t a = 0; a < 4; a++)
        for (size_t b = 0; b < 4; b++)
            for (size_t c = 0; c < 4; c++)
                for (size_t inner = 0; inner < 3; inner++)
                    for (size_t outer = 0; outer < 3; outer++)
                        for (int signs = 0; signs < 8; signs++)
                        {
                            unsigned w0 = widths[a], w1 = widths[b], w2 = widths[c];
                            if ((ops[inner] == ANVIL_OP_TRUNC ? w1 >= w0 : w1 <= w0) || (ops[outer] == ANVIL_OP_TRUNC ? w2 >= w1 : w2 <= w1))
                                continue;
                            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
                            anvil_module_t *module = anvil_module_create(ctx, "casts");
                            anvil_type_t *(*const makers[2][4])(anvil_ctx_t *) = {
                                { anvil_type_u8, anvil_type_u16, anvil_type_u32, anvil_type_u64 },
                                { anvil_type_i8, anvil_type_i16, anvil_type_i32, anvil_type_i64 },
                            };
                            anvil_type_t *t0 = makers[signs & 1][a](ctx), *t1 = makers[(signs >> 1) & 1][b](ctx), *t2 = makers[(signs >> 2) & 1][c](ctx);
                            anvil_func_t *function = anvil_func_create(module, "chain", anvil_type_func(ctx, t2, &t0, 1, false), ANVIL_LINK_EXTERNAL);
                            anvil_set_insert_point(ctx, anvil_func_get_entry(function));
                            anvil_value_t *x = anvil_func_get_param(function, 0);
                            anvil_value_t *(*const builders[3])(anvil_ctx_t *, anvil_value_t *, anvil_type_t *, const char *) = {
                                anvil_build_sext, anvil_build_zext, anvil_build_trunc,
                            };
                            anvil_value_t *middle = builders[inner](ctx, x, t1, "middle");
                            anvil_build_ret(ctx, builders[outer](ctx, middle, t2, "result"));
                            bool valid = anvil_pass_const_fold(function) != ANVIL_PASS_RUN_ERROR;
                            const anvil_value_t *result = function->entry->last->operands[0];
                            const anvil_instr_t *cast = result->kind == ANVIL_VAL_INSTR ? result->data.instr : NULL;
                            /* Only a zext of a sext, an extension of a truncation and a
                             * truncation back to the source's width but not its type stay
                             * two casts. */
                            bool kept = ops[inner] == ANVIL_OP_TRUNC ? ops[outer] != ANVIL_OP_TRUNC
                                      : ops[outer] == ANVIL_OP_TRUNC ? w2 == w0 && (signs & 1) != ((signs >> 2) & 1)
                                                                     : ops[outer] == ANVIL_OP_ZEXT && ops[inner] == ANVIL_OP_SEXT;
                            valid &= result == x || (cast && cast->num_operands == 1 && (cast->operands[0] == x || (kept && cast->operands[0] == middle)));
                            for (size_t s = 0; valid && s < sizeof(samples) / sizeof(samples[0]); s++)
                            {
                                uint64_t expected = cast_value(ops[outer], w1, w2, cast_value(ops[inner], w0, w1, samples[s]));
                                uint64_t got = result == x ? cast_value(ANVIL_OP_ZEXT, w0, w2, samples[s])
                                             : cast->operands[0] == x ? cast_value(cast->op, w0, w2, samples[s])
                                                                      : cast_value(cast->op, w1, w2, cast_value(ops[inner], w0, w1, samples[s]));
                                valid &= got == expected;
                            }
                            char error[256] = { 0 };
                            valid &= anvil_func_verify(function, error, sizeof(error));
                            anvil_module_destroy(module);
                            anvil_ctx_destroy(ctx);
                            if (!valid)
                            {
                                fprintf(stderr, "cast chain failed: %u -(%d)-> %u -(%d)-> %u signs=%d %s\n", w0, (int)ops[inner], w1, (int)ops[outer], w2, signs, error);
                                return false;
                            }
                        }
    return true;
}

/* a[1][2] through two GEPs of constant indices is one GEP of a (its
 * offset one displacement); a variable row (a[i][2]) keeps its own GEP. */
static bool gep_chains(void)
{
    for (int variable = 0; variable < 2; variable++)
    {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "geps");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *row = anvil_type_array(ctx, i32, 4);
        anvil_type_t *params[] = { anvil_type_ptr(ctx, row), i64 };
        anvil_func_t *function = anvil_func_create(module, "element", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *base = anvil_func_get_param(function, 0);
        anvil_value_t *outer[] = { variable ? anvil_func_get_param(function, 1) : anvil_const_i64(ctx, 1) };
        anvil_value_t *line = anvil_build_gep(ctx, row, base, outer, 1, "row");
        anvil_value_t *inner[] = { anvil_const_i64(ctx, 0), anvil_const_i64(ctx, 2) };
        anvil_value_t *cell = anvil_build_gep(ctx, row, line, inner, 2, "cell");
        anvil_build_ret(ctx, anvil_build_load(ctx, i32, cell, "value"));
        bool valid = anvil_pass_const_fold(function) != ANVIL_PASS_RUN_ERROR;
        const anvil_instr_t *load = anvil_func_get_entry(function)->last->operands[0]->data.instr;
        const anvil_instr_t *gep = load->operands[0]->kind == ANVIL_VAL_INSTR ? load->operands[0]->data.instr : NULL;
        valid &= gep && gep->op == ANVIL_OP_GEP && (variable ? gep->operands[0] == line : gep->operands[0] == base && gep->num_operands == 3);
        char error[256] = { 0 };
        valid &= anvil_func_verify(function, error, sizeof(error));
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
        if (!valid)
        {
            fprintf(stderr, "gep chain failed (variable=%d): %s\n", variable, error);
            return false;
        }
    }
    return true;
}

/* a / b and a % b of a divisor not constant: one division, the remainder
 * a - q * b, whichever comes first; a call between keeps them apart (it
 * might not return, and the division would then trap where nothing did). */
static bool quotient_reuse(void)
{
    bool valid = true;
    for (int shape = 0; shape < 3; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "quotient");
        anvil_type_t *type = anvil_type_u32(ctx);
        anvil_type_t *params[] = {type, type};
        anvil_func_t *function = anvil_func_create(module, "both", anvil_type_func(ctx, type, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *a = anvil_func_get_param(function, 0), *b = anvil_func_get_param(function, 1);
        anvil_value_t *first = shape == 0 ? anvil_build_udiv(ctx, a, b, "q") : anvil_build_umod(ctx, a, b, "r");
        if (shape == 2)
            anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "call", &(anvil_value_t *){ NULL });
        anvil_value_t *second = shape == 0 ? anvil_build_umod(ctx, a, b, "r") : anvil_build_udiv(ctx, a, b, "q");
        anvil_build_ret(ctx, anvil_build_add(ctx, first, second, "sum"));
        anvil_pass_result_t status = anvil_pass_strength_reduce(function);
        size_t divisions = 0, remainders = 0;
        for (anvil_instr_t *instr = function->entry->first; instr; instr = instr->next) {
            divisions += instr->op == ANVIL_OP_UDIV;
            remainders += instr->op == ANVIL_OP_UMOD;
        }
        char error[256] = { 0 };
        bool ok = anvil_func_verify(function, error, sizeof(error)) && divisions == 1 &&
                  (shape == 2 ? status == ANVIL_PASS_RUN_UNCHANGED && remainders == 1 : status == ANVIL_PASS_RUN_CHANGED && remainders == 0);
        if (!ok)
            fprintf(stderr, "quotient reuse shape %d: status=%d divisions=%zu remainders=%zu error=%s\n", shape, status, divisions, remainders, error);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* Unsigned word division by a constant: one widened product and shift
 * where words widen for nothing (x86-64), the high-half multiply where
 * they do not (PowerPC); either folds back to the quotient and remainder. */
static bool widened_division(void)
{
    static const uint32_t values[] = {0, 1, 9, 10, 123456789, 1811939328, 1811939329, 4294967295u};
    static const uint32_t divisors[] = {10, 1811939329, 7};
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_PPC64LE};
    bool valid = true;
    for (size_t a = 0; a < 2; a++)
        for (size_t d = 0; d < 3; d++)
            for (size_t v = 0; v < sizeof(values) / sizeof(values[0]); v++)
                for (int modulo = 0; modulo < 2; modulo++) {
                    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
                    anvil_module_t *module = anvil_module_create(ctx, "widened");
                    anvil_type_t *type = anvil_type_u32(ctx);
                    anvil_func_t *function = anvil_func_create(module, "calculate", anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
                    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
                    anvil_value_t *left = anvil_const_u32(ctx, values[v]), *right = anvil_const_u32(ctx, divisors[d]);
                    anvil_build_ret(ctx, modulo ? anvil_build_umod(ctx, left, right, "r") : anvil_build_udiv(ctx, left, right, "q"));
                    bool ok = anvil_pass_strength_reduce(function) == ANVIL_PASS_RUN_CHANGED;
                    bool umulh = false, mul64 = false;
                    for (anvil_instr_t *instr = function->entry->first; instr; instr = instr->next) {
                        umulh |= instr->op == ANVIL_OP_UMULH;
                        mul64 |= instr->op == ANVIL_OP_MUL && instr->result->type->size == 8;
                    }
                    /* 7's multiplier needs the add step: the high half there too. */
                    bool widened = arches[a] == ANVIL_ARCH_X86_64 && divisors[d] != 7;
                    ok &= widened ? mul64 && !umulh : umulh && !mul64;
                    while (anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED)
                        ;
                    anvil_value_t *result = function->entry->last->operands[0];
                    uint32_t expected = modulo ? values[v] % divisors[d] : values[v] / divisors[d];
                    ok &= result->kind == ANVIL_VAL_CONST_INT && (uint32_t)result->data.i == expected;
                    if (!ok)
                        fprintf(stderr, "widened division: arch %d %u %c %u\n", (int)arches[a], values[v], modulo ? '%' : '/', divisors[d]);
                    valid &= ok;
                    anvil_module_destroy(module);
                    anvil_ctx_destroy(ctx);
                }
    return valid;
}

/* The high half of a product of constants folds on every target, at 32 bits
 * (whose product does not fit a signed 64-bit integer) and at 64:
 * UMULH(2^32 - 1, 2^32 - 1) is 2^32 - 2, SMULH(-1, -1) is 0,
 * SMULH(INT32_MIN, INT32_MIN) is 2^30. */
static bool mul_high_folds(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_X86, ANVIL_ARCH_X86_64, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390,
                                          ANVIL_ARCH_ZARCH, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE, ANVIL_ARCH_ARM64};
    static const struct {
        bool wide;
        bool is_signed;
        uint64_t left;
        uint64_t right;
        uint64_t high;
    } cases[] = {
        {false, false, 0xffffffffu, 0xffffffffu, 0xfffffffeu},
        {false, true, 0xffffffffu, 0xffffffffu, 0},
        {false, true, 0x80000000u, 0x80000000u, 0x40000000u},
        {false, true, 0xffffffffu, 2, 0xffffffffu},
        {true, false, UINT64_MAX, UINT64_MAX, UINT64_MAX - 1},
        {true, true, UINT64_MAX, UINT64_MAX, 0},
    };
    bool valid = true;
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++)
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_module_t *module = anvil_module_create(ctx, "mul_high");
            anvil_type_t *type = cases[c].wide ? (cases[c].is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx))
                                               : (cases[c].is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx));
            anvil_func_t *function = anvil_func_create(module, "high", anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(function));
            anvil_value_t *left = cases[c].wide ? (cases[c].is_signed ? anvil_const_i64(ctx, (int64_t)cases[c].left) : anvil_const_u64(ctx, cases[c].left))
                                                : (cases[c].is_signed ? anvil_const_i32(ctx, (int32_t)cases[c].left) : anvil_const_u32(ctx, (uint32_t)cases[c].left));
            anvil_value_t *right = cases[c].wide ? (cases[c].is_signed ? anvil_const_i64(ctx, (int64_t)cases[c].right) : anvil_const_u64(ctx, cases[c].right))
                                                 : (cases[c].is_signed ? anvil_const_i32(ctx, (int32_t)cases[c].right) : anvil_const_u32(ctx, (uint32_t)cases[c].right));
            anvil_build_ret(ctx, cases[c].is_signed ? anvil_build_smulh(ctx, left, right, "high") : anvil_build_umulh(ctx, left, right, "high"));
            while (anvil_pass_const_fold(function) == ANVIL_PASS_RUN_CHANGED)
                ;
            anvil_value_t *result = function->entry->last->operands[0];
            uint64_t mask = cases[c].wide ? UINT64_MAX : 0xffffffffu;
            bool ok = result->kind == ANVIL_VAL_CONST_INT && ((uint64_t)result->data.i & mask) == cases[c].high;
            if (!ok)
                fprintf(stderr, "mul high fold: arch %d case %zu\n", (int)arches[a], c);
            valid &= ok;
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    return valid;
}

/* Loads at constant offsets from read-only data fold to its value: a
 * constant global's element (of an array constant, or of anvil_const_zero),
 * a string literal's byte; not a global that
 * may change or be replaced (weak), nor a load across two elements. */
static bool constant_loads(void)
{
    bool valid = true;
    for (int shape = 0; shape < 6; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "constant_loads");
        anvil_type_t *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx), *i8 = anvil_type_i8(ctx);
        anvil_value_t *elements[] = {anvil_const_i16(ctx, 10), anvil_const_i16(ctx, 20), anvil_const_i16(ctx, 30)};
        anvil_type_t *array = anvil_type_array(ctx, i16, 3);
        anvil_value_t *table = anvil_module_add_global(module, "table", array, shape == 2 ? ANVIL_LINK_WEAK : ANVIL_LINK_INTERNAL);
        anvil_global_set_initializer(table, shape == 5 ? anvil_const_zero(ctx, array) : anvil_const_array(ctx, i16, elements, 3));
        anvil_global_set_constant(table, shape != 1);
        anvil_type_t *result = shape == 3 ? i32 : shape == 4 ? i8 : i16;
        anvil_func_t *function = anvil_func_create(module, "read", anvil_type_func(ctx, result, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *index[] = {anvil_const_i32(ctx, 1)}, *element[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 1)};
        anvil_value_t *address = shape == 4 ? anvil_build_gep(ctx, i8, anvil_const_string(ctx, "hello"), index, 1, "byte")
                                            : anvil_build_gep(ctx, array, table, element, 2, "element");
        if (shape == 3)
            address = anvil_build_bitcast(ctx, address, anvil_type_ptr(ctx, i32), "wider");
        bool built = address && anvil_build_ret(ctx, anvil_build_load(ctx, result, address, "value"));
        anvil_pass_const_fold(function);
        anvil_value_t *value = built ? function->entry->last->operands[0] : NULL;
        if (!value) {
            fprintf(stderr, "constant load shape %d: not built\n", shape);
            valid = false;
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
            continue;
        }
        bool folds = shape == 0 || shape == 4 || shape == 5;
        long expected = shape == 4 ? 'e' : shape == 5 ? 0 : 20;
        bool ok = folds ? value->kind == ANVIL_VAL_CONST_INT && value->data.i == expected : value->kind == ANVIL_VAL_INSTR;
        if (!ok)
            fprintf(stderr, "constant load shape %d: kind %d\n", shape, (int)value->kind);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* bitcast(bitcast x) is one bitcast, a bitcast to its operand's own type
 * is the operand: a function pointer cast back is the function, so its
 * call is direct. */
static bool bitcast_folds(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "bitcasts");
    anvil_type_t *i32 = anvil_type_i32(ctx), *byte = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_type_t *callee_type = anvil_type_func(ctx, i32, &i32, 1, false);
    anvil_func_t *callee = anvil_func_create(module, "callee", callee_type, ANVIL_LINK_INTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(callee));
    anvil_build_ret(ctx, anvil_func_get_param(callee, 0));
    anvil_func_t *caller = anvil_func_create(module, "caller", anvil_type_func(ctx, i32, &i32, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
    anvil_value_t *function = anvil_func_get_value(callee);
    anvil_value_t *erased = anvil_build_bitcast(ctx, function, byte, "erased");
    anvil_value_t *restored = anvil_build_bitcast(ctx, erased, function->type, "restored");
    anvil_value_t *args[] = {anvil_func_get_param(caller, 0)};
    anvil_value_t *result = NULL;
    bool valid = anvil_build_call_checked(ctx, restored, args, 1, "call", &result) && result;
    anvil_build_ret(ctx, result);
    while (anvil_pass_const_fold(caller) == ANVIL_PASS_RUN_CHANGED)
        ;
    anvil_instr_t *call = result ? result->data.instr : NULL;
    valid &= call && call->operands[0] == function;
    if (!valid)
        fprintf(stderr, "bitcast folds: the call is not direct\n");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* select(c, 1, 0) is zext(c) (c itself for a boolean result), select(c,
 * -1, 0) sext(c), select(c, x + 1, x) x + zext(c), equal arms the arm;
 * the IR stays valid. */
static bool select_folds(void)
{
    bool valid = true;
    for (int shape = 0; shape < 5; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "selects");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i1 = anvil_type_i1(ctx), *type = shape == 4 ? i1 : i32;
        anvil_type_t *params[] = {i32, i32};
        anvil_func_t *function = anvil_func_create(module, "choose", anvil_type_func(ctx, type, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *x = anvil_func_get_param(function, 0), *y = anvil_func_get_param(function, 1);
        anvil_value_t *c = anvil_build_cmp_lt(ctx, x, y, "c");
        anvil_value_t *then = shape == 0 ? anvil_const_i32(ctx, 1) : shape == 1 ? anvil_const_i32(ctx, -1) : shape == 2 ? anvil_build_add(ctx, x, anvil_const_i32(ctx, 1), "next")
                            : shape == 3 ? x : anvil_const_i1(ctx, true);
        anvil_value_t *otherwise = shape <= 1 ? anvil_const_i32(ctx, 0) : shape == 4 ? anvil_const_i1(ctx, false) : x;
        anvil_build_ret(ctx, anvil_build_select(ctx, c, then, otherwise, "chosen"));
        anvil_pass_const_fold(function);
        anvil_value_t *returned = function->entry->last->operands[0];
        anvil_op_t expected[] = {ANVIL_OP_ZEXT, ANVIL_OP_SEXT, ANVIL_OP_ADD};
        bool ok = shape == 3 ? returned == x : shape == 4 ? returned == c : returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == expected[shape];
        char error[256] = {0};
        ok &= anvil_func_verify(function, error, sizeof(error));
        if (!ok)
            fprintf(stderr, "select folds shape %d: %s\n", shape, error);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* -(-x) is x; -select(c, -x, 7) is select(c, x, -7) when the negation
 * alone reads the select; a select read elsewhere too, or an arm whose
 * negation does not fold, keeps the negation. */
static bool negation_folds(void)
{
    bool valid = true;
    for (int shape = 0; shape < 4; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "negations");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32, i32};
        anvil_func_t *function = anvil_func_create(module, "negate", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *x = anvil_func_get_param(function, 0), *y = anvil_func_get_param(function, 1);
        anvil_value_t *negated = anvil_build_neg(ctx, x, "negated"), *result;
        if (shape == 0) {
            result = anvil_build_neg(ctx, negated, "again");
        } else {
            anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, x, y, "c"), shape == 3 ? x : negated, anvil_const_i32(ctx, 7), "chosen");
            result = anvil_build_neg(ctx, chosen, "count");
            if (shape == 2)
                result = anvil_build_add(ctx, result, chosen, "both");
        }
        anvil_build_ret(ctx, result);
        anvil_pass_const_fold(function);
        anvil_value_t *returned = function->entry->last->operands[0];
        const anvil_instr_t *made = returned->kind == ANVIL_VAL_INSTR ? returned->data.instr : NULL;
        bool ok;
        if (shape == 0)
            ok = returned == x;
        else if (shape == 1)
            ok = made && made->op == ANVIL_OP_SELECT && made->operands[1] == x && made->operands[2]->kind == ANVIL_VAL_CONST_INT &&
                 made->operands[2]->data.i == -7;
        else if (shape == 2)
            ok = made && made->op == ANVIL_OP_ADD && made->operands[0]->kind == ANVIL_VAL_INSTR && made->operands[0]->data.instr->op == ANVIL_OP_NEG;
        else
            ok = made && made->op == ANVIL_OP_NEG;
        char error[256] = {0};
        ok &= anvil_func_verify(function, error, sizeof(error));
        if (!ok)
            fprintf(stderr, "negation folds shape %d: %s\n", shape, error);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* Every spelling of an absolute value as a select is ABS where the target
 * prices it, otherwise (x ^ s) - s (a word pair's, at 64 bits on 32-bit
 * targets): zero on either side, strict or not, and a compare of the
 * narrow value x extends; the negated value on the wrong arm, or x a zero
 * extension, stays a select. */
static anvil_value_t *abs_spelling(anvil_ctx_t *ctx, int shape, anvil_value_t *narrow, anvil_value_t *x, anvil_value_t *minus)
{
    anvil_value_t *zero = x->type->size == 8 ? anvil_const_i64(ctx, 0) : anvil_const_i32(ctx, 0), *narrow_zero = anvil_const_i16(ctx, 0);
    switch (shape) {
    case 0:
        return anvil_build_select(ctx, anvil_build_cmp_lt(ctx, x, zero, "c"), minus, x, "r");
    case 1:
        return anvil_build_select(ctx, anvil_build_cmp_gt(ctx, zero, x, "c"), minus, x, "r");
    case 2:
        return anvil_build_select(ctx, anvil_build_cmp_lt(ctx, zero, x, "c"), x, minus, "r");
    case 3:
        return anvil_build_select(ctx, anvil_build_cmp_le(ctx, x, zero, "c"), minus, x, "r");
    case 4:
        return anvil_build_select(ctx, anvil_build_cmp_gt(ctx, x, zero, "c"), x, minus, "r");
    case 5:
        return anvil_build_select(ctx, anvil_build_cmp_le(ctx, zero, x, "c"), x, minus, "r");
    case 6:
        return anvil_build_select(ctx, anvil_build_cmp_ge(ctx, x, zero, "c"), x, minus, "r");
    case 7:
        return anvil_build_select(ctx, anvil_build_cmp_ge(ctx, zero, x, "c"), minus, x, "r");
    case 8:
        return anvil_build_select(ctx, anvil_build_cmp_lt(ctx, narrow, narrow_zero, "c"), minus, x, "r");
    case 9:
        return anvil_build_select(ctx, anvil_build_cmp_lt(ctx, x, zero, "c"), x, minus, "r");
    default:
        return anvil_build_select(ctx, anvil_build_cmp_lt(ctx, narrow, narrow_zero, "c"), minus, x, "r");
    }
}

enum { ABS_SPELLINGS = 9, ABS_SHAPES = 11 };

static bool abs_spelling_case(anvil_arch_t arch, bool wide, int shape, bool *written)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "abs");
    anvil_type_t *type = wide ? anvil_type_i64(ctx) : anvil_type_i32(ctx), *params[] = {anvil_type_i16(ctx)};
    anvil_func_t *function = anvil_func_create(module, "magnitude", anvil_type_func(ctx, type, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *narrow = anvil_func_get_param(function, 0);
    anvil_value_t *x = shape == ABS_SHAPES - 1 ? anvil_build_zext(ctx, narrow, type, "x") : anvil_build_sext(ctx, narrow, type, "x");
    anvil_build_ret(ctx, abs_spelling(ctx, shape, narrow, x, anvil_build_neg(ctx, x, "minus")));
    anvil_pass_const_fold(function);
    anvil_value_t *returned = function->entry->last->operands[0];
    anvil_op_t op = returned->kind == ANVIL_VAL_INSTR ? returned->data.instr->op : ANVIL_OP_NOP;
    bool ok = shape < ABS_SPELLINGS ? (op == ANVIL_OP_ABS && returned->data.instr->operands[0] == x) || op == ANVIL_OP_SUB : op == ANVIL_OP_SELECT;
    *written |= shape < ABS_SPELLINGS && op == ANVIL_OP_SUB;
    char error[256] = {0};
    ok &= anvil_func_verify(function, error, sizeof(error));
    if (!ok)
        fprintf(stderr, "abs spelling %d on arch %d (%d bits): op %d %s\n", shape, (int)arch, wide ? 64 : 32, (int)op, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return ok;
}

static bool abs_spellings(void)
{
    bool valid = true, written = false;
    for (int wide = 0; wide < 2; wide++) {
        for (anvil_arch_t arch = ANVIL_ARCH_X86; arch < ANVIL_ARCH_COUNT; arch++) {
            for (int shape = 0; shape < ABS_SHAPES; shape++)
                valid &= abs_spelling_case(arch, wide, shape, &written);
        }
    }
    if (!written)
        fprintf(stderr, "abs spellings: no target wrote the sign mask form\n");
    return valid && written;
}

/* (a < b) == 0 is a >= b, (a < b) != 0 is a < b; an FP compare stays. */
static bool boolean_compares(void)
{
    bool valid = true;
    for (int shape = 0; shape < 3; shape++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "booleans");
        anvil_type_t *operand = shape == 2 ? anvil_type_f64(ctx) : anvil_type_i32(ctx), *i1 = anvil_type_i1(ctx);
        anvil_type_t *params[] = {operand, operand};
        anvil_func_t *function = anvil_func_create(module, "negate", anvil_type_func(ctx, i1, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *a = anvil_func_get_param(function, 0), *b = anvil_func_get_param(function, 1);
        anvil_value_t *below = shape == 2 ? anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, b, "below") : anvil_build_cmp_lt(ctx, a, b, "below");
        anvil_value_t *test = shape == 1 ? anvil_build_cmp_ne(ctx, below, anvil_const_i1(ctx, false), "kept")
                                         : anvil_build_cmp_eq(ctx, below, anvil_const_i1(ctx, false), "not");
        anvil_build_ret(ctx, test);
        anvil_pass_const_fold(function);
        anvil_value_t *returned = function->entry->last->operands[0];
        bool ok = shape == 0 ? returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == ANVIL_OP_CMP_GE
                : shape == 1 ? returned == below
                             : returned == test;
        if (!ok)
            fprintf(stderr, "boolean compare shape %d\n", shape);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* A loop-carried int read only through sext and fed by the truncation of
 * a remainder that fits it (by 1811939329 < 2^31) stays 64-bit wide: one
 * i64 PHI, no extension per iteration; by 2^32 + 1 it may not fit. */
static bool widened_carried(void)
{
    bool valid = true;
    for (int fits = 0; fits < 2; fits++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "carried");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = {i64, i32};
        anvil_func_t *function = anvil_func_create(module, "carry", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *entry = anvil_func_get_entry(function), *loop = anvil_block_create(function, "loop"), *done = anvil_block_create(function, "done");
        anvil_set_insert_point(ctx, entry);
        anvil_build_br(ctx, loop);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *carried = anvil_build_phi(ctx, i32, "carried"), *i = anvil_build_phi(ctx, i32, "i");
        anvil_value_t *wide = anvil_build_sext(ctx, carried, i64, "wide");
        anvil_value_t *product = anvil_build_mul(ctx, wide, anvil_func_get_param(function, 0), "product");
        anvil_value_t *divisor = fits ? anvil_const_i64(ctx, 1811939329) : anvil_const_i64(ctx, INT64_C(4294967297));
        anvil_value_t *next = anvil_build_trunc(ctx, anvil_build_smod(ctx, product, divisor, "mod"), i32, "next");
        anvil_value_t *step = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "step");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, step, anvil_func_get_param(function, 1), "more"), loop, done);
        anvil_phi_add_incoming(carried, anvil_const_i32(ctx, 1), entry);
        anvil_phi_add_incoming(carried, next, loop);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
        anvil_phi_add_incoming(i, step, loop);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, wide);
        anvil_pass_strength_reduce(function);
        bool wide_phi = false;
        for (anvil_instr_t *instr = loop->first; instr && instr->op == ANVIL_OP_PHI; instr = instr->next)
            wide_phi |= instr->result->type->size == 8;
        char error[256] = {0};
        bool ok = anvil_func_verify(function, error, sizeof(error)) && wide_phi == (fits == 1);
        if (!ok)
            fprintf(stderr, "widened carried fits=%d: wide phi %d %s\n", fits, wide_phi, error);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* x / 7, x % 7 and both on one x, the quotient first or the remainder
 * (signed and unsigned, 32 and 64 bits): the reciprocal replaces the
 * division where the target prices the multiply-high and the steps cost
 * less than its division (anvil_ctx_division_cost), and a quotient beside
 * its remainder decides as the remainder does, in either order.  The
 * 31-bit SystemZ variants price DR in instructions, below MR's sequence,
 * and keep a signed division; an unsigned word's (a run-time loop) takes
 * MR corrected to the unsigned high half.  z/Architecture (MLGR corrected
 * by the signs before the z14's MGRK for a signed 64-bit quotient), x86,
 * ARM64 and PowerPC take the reciprocal. */
static bool division_pricing(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        bool keeps_signed;
    } targets[] = {
        {ANVIL_ARCH_X86_64, 0, false}, {ANVIL_ARCH_X86, 0, false},   {ANVIL_ARCH_ARM64, 0, false},
        {ANVIL_ARCH_PPC32, 0, false},  {ANVIL_ARCH_PPC64, 0, false}, {ANVIL_ARCH_PPC64LE, 0, false},
        {ANVIL_ARCH_ZARCH, 0, false},  {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, false},
        {ANVIL_ARCH_S390, 0, true},    {ANVIL_ARCH_S370, 0, true},
    };
    enum { QUOTIENT, REMAINDER, QUOTIENT_THEN_REMAINDER, REMAINDER_THEN_QUOTIENT, SHAPES };
    enum { SIGNED = 1, WIDE = 2, KINDS = 4 };
    bool valid = true;
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        for (int kind = 0; kind < KINDS; kind++) {
            for (int shape = QUOTIENT; shape < SHAPES; shape++) {
                anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
                if (targets[t].cpu)
                    anvil_ctx_set_cpu(ctx, targets[t].cpu);
                anvil_module_t *module = anvil_module_create(ctx, "division_pricing");
                bool is_signed = kind & SIGNED, wide = kind & WIDE;
                anvil_type_t *type = wide ? (is_signed ? anvil_type_i64(ctx) : anvil_type_u64(ctx)) : (is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx));
                anvil_func_t *function = anvil_func_create(module, "divide", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
                anvil_set_insert_point(ctx, anvil_func_get_entry(function));
                anvil_value_t *x = anvil_func_get_param(function, 0);
                anvil_value_t *seven = wide ? (is_signed ? anvil_const_i64(ctx, 7) : anvil_const_u64(ctx, 7)) : (is_signed ? anvil_const_i32(ctx, 7) : anvil_const_u32(ctx, 7));
                /* The pair's second divisor a constant of its own, equal by value. */
                anvil_value_t *other = wide ? (is_signed ? anvil_const_i64(ctx, 7) : anvil_const_u64(ctx, 7)) : (is_signed ? anvil_const_i32(ctx, 7) : anvil_const_u32(ctx, 7));
                anvil_value_t *quotient = NULL, *remainder = NULL;
                if (shape == REMAINDER || shape == REMAINDER_THEN_QUOTIENT)
                    remainder = (is_signed ? anvil_build_smod : anvil_build_umod)(ctx, x, seven, "remainder");
                if (shape != REMAINDER)
                    quotient = (is_signed ? anvil_build_sdiv : anvil_build_udiv)(ctx, x, shape == REMAINDER_THEN_QUOTIENT ? other : seven, "quotient");
                if (shape == QUOTIENT_THEN_REMAINDER)
                    remainder = (is_signed ? anvil_build_smod : anvil_build_umod)(ctx, x, other, "remainder");
                anvil_build_ret(ctx, quotient && remainder ? anvil_build_add(ctx, quotient, remainder, "both") : quotient ? quotient : remainder);
                bool priced = anvil_vector_shape_cost(ctx, is_signed ? ANVIL_OP_SMULH : ANVIL_OP_UMULH, type, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
                bool known = anvil_ctx_division_cost(ctx, is_signed ? ANVIL_OP_SDIV : ANVIL_OP_UDIV, type) != 0;
                anvil_pass_strength_reduce(function);
                size_t divisions = 0;
                for (anvil_instr_t *instr = function->entry->first; instr; instr = instr->next)
                    divisions += instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_UDIV || instr->op == ANVIL_OP_SMOD || instr->op == ANVIL_OP_UMOD;
                size_t expected = (targets[t].keeps_signed && is_signed) || !priced ? (shape >= QUOTIENT_THEN_REMAINDER ? 2 : 1) : 0;
                char error[256] = {0};
                bool ok = known && anvil_func_verify(function, error, sizeof(error)) && divisions == expected;
                if (!ok)
                    fprintf(stderr, "division pricing: arch=%d cpu=%d kind=%d shape=%d divisions=%zu expected=%zu %s\n", (int)targets[t].arch,
                            (int)targets[t].cpu, kind, shape, divisions, expected, error);
                valid &= ok;
                anvil_module_destroy(module);
                anvil_ctx_destroy(ctx);
            }
        }
    }
    return valid;
}


/* x + c == k becomes x == k - c and x - c == k becomes x == k + c, modulo
 * the width (u8: x + 200 == 10 is x == 66), for == and != and with the
 * constant on either side of the sum (x + c) or of the compare, when the
 * compare is the sum's only reader; a sum read elsewhere too stays
 * compared.  `allowance`: allocations allowed before a failure (SIZE_MAX:
 * none fails); a failed run leaves verifiable IR. */
static bool offset_equality(unsigned shape, size_t allowance, bool *completed)
{
    bool subtract = shape & 1, constant_first = shape & 2, shared = shape & 4, not_equal = shape & 8, bound_first = shape & 16;
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "offsets");
    anvil_type_t *u8 = anvil_type_u8(ctx), *i1 = anvil_type_i1(ctx);
    anvil_type_t *params[] = {u8, anvil_type_ptr(ctx, u8)};
    anvil_func_t *function = anvil_func_create(module, "offset", anvil_type_func(ctx, i1, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(function));
    anvil_value_t *x = anvil_func_get_param(function, 0), *c = anvil_const_u8(ctx, 200), *k = anvil_const_u8(ctx, 10);
    anvil_value_t *sum = subtract ? anvil_build_sub(ctx, x, c, "sum") : constant_first ? anvil_build_add(ctx, c, x, "sum") : anvil_build_add(ctx, x, c, "sum");
    if (shared)
        anvil_build_store(ctx, sum, anvil_func_get_param(function, 1));
    anvil_value_t *left = bound_first ? k : sum, *right = bound_first ? sum : k;
    anvil_value_t *test = not_equal ? anvil_build_cmp_ne(ctx, left, right, "test") : anvil_build_cmp_eq(ctx, left, right, "test");
    anvil_build_ret(ctx, test);
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t result = anvil_pass_strength_reduce(function);
    anvil_test_fail_alloc_after(ctx, SIZE_MAX);
    *completed = result != ANVIL_PASS_RUN_ERROR;
    bool valid = anvil_func_verify(function, NULL, 0);
    const anvil_instr_t *compare = test->data.instr;
    int side = bound_first ? 1 : 0;
    if (*completed && shared)
        valid &= compare->operands[side] == sum;
    else if (*completed)
        valid &= compare->operands[side] == x && compare->operands[1 - side]->kind == ANVIL_VAL_CONST_INT &&
                 anvil_const_int_unsigned_value(compare->operands[1 - side]) == (subtract ? 210u : 66u);
    if (!valid)
        fprintf(stderr, "offset equality shape %u allowance %zu\n", shape, allowance);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool offset_equalities(void)
{
    for (unsigned shape = 0; shape < 32; shape++) {
        if ((shape & 1) && (shape & 2))
            continue;
        bool completed = false;
        if (!offset_equality(shape, SIZE_MAX, &completed) || !completed)
            return false;
        completed = false;
        for (size_t allowance = 0; !completed; allowance++)
            if (allowance > 100 || !offset_equality(shape, allowance, &completed))
                return false;
    }
    return true;
}

/* x * 2.0 and 2.0 * x (f64, f32) become x + x under IEEE arithmetic on
 * every target; a product by 2.5 or -2.0 stays, and so does every product
 * under the hexadecimal format (S/370, and z/Architecture set to it).
 * With contraction on a target with FMA, x * 2.0 + c is one FMA.  A
 * <2 x double> times a splat of 2.0 becomes a lane add where the target
 * adds those lanes (checked in the IR alone: a target without the vector
 * unit takes no such product to code generation). */
static bool doubling_folds(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_fp_format_t format;
        bool ieee;
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_FP_UNSPECIFIED, true}, {ANVIL_ARCH_X86, ANVIL_FP_UNSPECIFIED, true}, {ANVIL_ARCH_ARM64, ANVIL_FP_UNSPECIFIED, true},
        {ANVIL_ARCH_PPC32, ANVIL_FP_UNSPECIFIED, true},  {ANVIL_ARCH_PPC64, ANVIL_FP_UNSPECIFIED, true}, {ANVIL_ARCH_PPC64LE, ANVIL_FP_UNSPECIFIED, true},
        {ANVIL_ARCH_ZARCH, ANVIL_FP_UNSPECIFIED, true},  {ANVIL_ARCH_ZARCH, ANVIL_FP_HFP, false},       {ANVIL_ARCH_S370, ANVIL_FP_UNSPECIFIED, false},
    };
    bool valid = true;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        if (cases[c].format != ANVIL_FP_UNSPECIFIED)
            anvil_ctx_set_fp_format(ctx, cases[c].format);
        anvil_module_t *module = anvil_module_create(ctx, "doubling");
        anvil_type_t *f64 = anvil_type_f64(ctx), *f32 = anvil_type_f32(ctx);
        anvil_type_t *params[] = {f64, f32};
        anvil_func_t *function = anvil_func_create(module, "twice", anvil_type_func(ctx, f64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *x = anvil_func_get_param(function, 0), *y = anvil_func_get_param(function, 1);
        anvil_value_t *wide = anvil_build_fmul(ctx, x, anvil_const_f64(ctx, 2.0), "wide");
        anvil_value_t *narrow = anvil_build_fpext(ctx, anvil_build_fmul(ctx, anvil_const_f32(ctx, 2.0f), y, "narrow"), f64, "narrow.wide");
        anvil_value_t *kept = anvil_build_fmul(ctx, x, anvil_const_f64(ctx, 2.5), "kept");
        anvil_value_t *negated = anvil_build_fmul(ctx, x, anvil_const_f64(ctx, -2.0), "negated");
        anvil_value_t *sum = anvil_build_fadd(ctx, anvil_build_fadd(ctx, wide, narrow, "first"), anvil_build_fadd(ctx, kept, negated, "second"), "sum");
        anvil_build_ret(ctx, sum);

        anvil_func_t *fused = anvil_func_create(module, "fused", anvil_type_func(ctx, f64, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_func_set_fp_contraction(fused, true);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fused));
        anvil_value_t *z = anvil_func_get_param(fused, 0);
        anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_build_fmul(ctx, z, anvil_const_f64(ctx, 2.0), "product"), anvil_const_f64(ctx, 1.5), "fused"));

        anvil_module_t *vector_module = anvil_module_create(ctx, "doubling_lanes");
        anvil_type_t *lanes_type = anvil_type_vector(ctx, f64, 2);
        anvil_func_t *lanes = anvil_func_create(vector_module, "lanes", anvil_type_func(ctx, lanes_type, &lanes_type, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(lanes));
        anvil_value_t *two = anvil_build_splat(ctx, anvil_const_f64(ctx, 2.0), lanes_type, "two");
        anvil_build_ret(ctx, anvil_build_fmul(ctx, two, anvil_func_get_param(lanes, 0), "doubled"));

        anvil_pass_result_t status = anvil_pass_strength_reduce(function);
        anvil_pass_result_t fused_status = anvil_pass_strength_reduce(fused);
        anvil_pass_result_t lanes_status = anvil_pass_strength_reduce(lanes);
        bool adds_lanes = cases[c].ieee && anvil_vector_shape_cost(ctx, ANVIL_OP_FADD, lanes_type, ANVIL_VECTOR_SHAPE_LANES) != 0;
        size_t lane_products = 0, lane_doublings = 0;
        for (anvil_instr_t *instr = lanes->entry->first; instr; instr = instr->next) {
            lane_products += instr->op == ANVIL_OP_FMUL;
            lane_doublings += instr->op == ANVIL_OP_FADD && instr->operands[0] == anvil_func_get_param(lanes, 0) && instr->operands[1] == instr->operands[0];
        }
        size_t products = 0, doublings = 0, fmas = 0, fused_doublings = 0;
        for (anvil_instr_t *instr = function->entry->first; instr; instr = instr->next) {
            products += instr->op == ANVIL_OP_FMUL;
            doublings += instr->op == ANVIL_OP_FADD && instr->operands[0] == instr->operands[1] && (instr->operands[0] == x || instr->operands[0] == y);
        }
        for (anvil_instr_t *instr = fused->entry->first; instr; instr = instr->next) {
            fmas += instr->op == ANVIL_OP_FMA;
            fused_doublings += instr->op == ANVIL_OP_FADD && instr->operands[0] == instr->operands[1];
        }
        bool has_fma = anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, f64, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
        char error[256] = {0};
        char *assembly = NULL;
        size_t length = 0;
        bool ok = anvil_func_verify(function, error, sizeof(error)) && anvil_func_verify(fused, error, sizeof(error)) &&
                  (cases[c].ieee ? status == ANVIL_PASS_RUN_CHANGED && products == 2 && doublings == 2 : products == 4 && doublings == 0) &&
                  fused_status != ANVIL_PASS_RUN_ERROR && (has_fma ? fmas == 1 && fused_doublings == 0 : fused_doublings == (cases[c].ieee ? 1u : 0u)) &&
                  lanes_status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(lanes, error, sizeof(error)) &&
                  (adds_lanes ? lane_products == 0 && lane_doublings == 1 : lane_products == 1 && lane_doublings == 0) &&
                  anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        if (!ok)
            fprintf(stderr, "doubling arch %d format %d: status=%d products=%zu doublings=%zu fmas=%zu fused=%zu lanes=%zu/%zu error=%s\n",
                    (int)cases[c].arch, (int)cases[c].format, status, products, doublings, fmas, fused_doublings, lane_products, lane_doublings, error);
        valid &= ok;
        free(assembly);
        anvil_module_destroy(vector_module);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

/* Compares and sign operations of FP constants fold where f32 and f64 are
 * IEEE 754: every IEEE target and z/Architecture with its IEEE default
 * (ANVIL_FP_HFP_IEEE) or set to IEEE; under the hexadecimal format
 * (z/Architecture set to it, S/370) two constants may round to one value,
 * so they stay. */
static bool fp_constant_folds(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_fp_format_t format;
        bool ieee;
    } cases[] = {
        {ANVIL_ARCH_X86_64, ANVIL_FP_UNSPECIFIED, true}, {ANVIL_ARCH_ARM64, ANVIL_FP_UNSPECIFIED, true}, {ANVIL_ARCH_ZARCH, ANVIL_FP_UNSPECIFIED, true},
        {ANVIL_ARCH_ZARCH, ANVIL_FP_IEEE754, true},      {ANVIL_ARCH_ZARCH, ANVIL_FP_HFP, false},       {ANVIL_ARCH_S370, ANVIL_FP_UNSPECIFIED, false},
    };
    bool valid = true;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[c].arch, NULL);
        if (cases[c].format != ANVIL_FP_UNSPECIFIED)
            anvil_ctx_set_fp_format(ctx, cases[c].format);
        anvil_module_t *module = anvil_module_create(ctx, "fp_constants");
        anvil_type_t *i1 = anvil_type_i1(ctx);
        anvil_func_t *function = anvil_func_create(module, "constants", anvil_type_func(ctx, i1, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(function));
        anvil_value_t *negated = anvil_build_fneg(ctx, anvil_const_f64(ctx, 1.5), "negated");
        anvil_value_t *magnitude = anvil_build_fabs(ctx, anvil_const_f64(ctx, -2.5), "magnitude");
        anvil_value_t *below = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, anvil_const_f64(ctx, 1.0), anvil_const_f64(ctx, 2.0), "below");
        anvil_value_t *ordered = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, negated, magnitude, "ordered");
        anvil_build_ret(ctx, anvil_build_and(ctx, below, ordered, "both"));
        anvil_pass_result_t status = anvil_pass_const_fold(function);
        for (int round = 0; round < 4 && status == ANVIL_PASS_RUN_CHANGED; round++)
            if (anvil_pass_const_fold(function) != ANVIL_PASS_RUN_CHANGED)
                break;
        size_t left = 0;
        for (anvil_instr_t *instr = function->entry->first; instr; instr = instr->next)
            left += instr->op == ANVIL_OP_FNEG || instr->op == ANVIL_OP_FABS || instr->op == ANVIL_OP_FCMP;
        char error[256] = {0};
        bool ok = status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(function, error, sizeof(error)) && left == (cases[c].ieee ? 0u : 4u);
        if (!ok)
            fprintf(stderr, "fp constants arch %d format %d: status=%d left=%zu error=%s\n", (int)cases[c].arch, (int)cases[c].format, status, left, error);
        valid &= ok;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

int main(void)
{
    for (int value = -128; value <= 127; value++)
    {
        if (!narrow_case(value, false) || !narrow_case(value, true))
        {
            fprintf(stderr, "signed division reduction failed for %d\n", value);
            return 1;
        }
    }

    return allocation_failures(false) && allocation_failures(true) && constant_chains() && cast_chains() && gep_chains() && quotient_reuse() &&
                   widened_division() && mul_high_folds() && constant_loads() && bitcast_folds() && select_folds() && negation_folds() && boolean_compares() &&
                   widened_carried() && division_pricing() && reciprocal_allocation_failures() && offset_equalities() && doubling_folds() &&
                   fp_constant_folds() && shift_chains() && abs_spellings()
               ? 0
               : 1;
}
