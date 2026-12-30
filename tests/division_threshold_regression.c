/* Division by a constant decided at the price threshold, where pairing a
 * quotient with its remainder decides the outcome.  A test backend, put in
 * the ARM64 slot before the built-in ones, prices the multiply-high at 3
 * and a division between the reciprocal's quotient and its pair:
 *
 *   signed i32 / 7: SMULH 3, ADD, SAR, SHR, ADD and the multiplier constant,
 *   8 in all; the pair adds the product (3) and the subtraction (1), 12.
 *   A signed division costs 10: the quotient alone takes the reciprocal,
 *   the quotient beside its remainder (either order) and the remainder
 *   alone stay divisions.
 *
 *   unsigned i32 / 7 needs the "add" fix-up: UMULH 3, SUB, SHR, ADD, SHR
 *   and the constant, 8 again, the pair 12; an unsigned division costs 10
 *   too.
 *
 * A remainder in another block pairs with nothing: its quotient is weighed
 * alone.  The pair's divisors are equal constants built separately. */
#include "anvil/anvil.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

enum { ARCH_PRICED = ANVIL_ARCH_ARM64 };
enum { MULTIPLY_HIGH_PRICE = 3, DIVISION_PRICE = 10 };

static int failures;

static anvil_error_t no_codegen(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len)
{
    (void)be;
    (void)mod;
    (void)output;
    (void)len;
    return ANVIL_ERR_CODEGEN;
}

static unsigned priced_operation(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    (void)be;
    (void)type;
    return shape == ANVIL_VECTOR_SHAPE_SCALAR && (operation == ANVIL_OP_SMULH || operation == ANVIL_OP_UMULH) ? MULTIPLY_HIGH_PRICE : 0;
}

static unsigned priced_division(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type)
{
    (void)be;
    (void)operation;
    (void)type;
    return DIVISION_PRICE;
}

typedef enum { QUOTIENT, REMAINDER, QUOTIENT_THEN_REMAINDER, REMAINDER_THEN_QUOTIENT, REMAINDER_ELSEWHERE, SHAPES } shape_t;

static size_t count_divisions(const anvil_block_t *block)
{
    size_t divisions = 0;
    for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
        divisions += instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_UDIV || instr->op == ANVIL_OP_SMOD || instr->op == ANVIL_OP_UMOD;
    return divisions;
}

static void run_case(bool is_signed, shape_t shape)
{
    /* Divisions left in the entry block and in the other one. */
    static const size_t expected[SHAPES][2] = {{0, 0}, {1, 0}, {2, 0}, {2, 0}, {0, 1}};
    anvil_ctx_t *ctx = anvil_ctx_create_for_target((anvil_arch_t)ARCH_PRICED, NULL);
    if (!ctx) {
        printf("FAIL: no context for the priced backend\n");
        failures++;
        return;
    }
    anvil_module_t *module = anvil_module_create(ctx, "threshold");
    anvil_type_t *type = is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
    anvil_func_t *function = anvil_func_create(module, "divide", anvil_type_func(ctx, type, &type, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *entry = anvil_func_get_entry(function), *other = shape == REMAINDER_ELSEWHERE ? anvil_block_create(function, "other") : NULL;
    anvil_set_insert_point(ctx, entry);
    anvil_value_t *x = anvil_func_get_param(function, 0);
    anvil_value_t *seven = is_signed ? anvil_const_i32(ctx, 7) : anvil_const_u32(ctx, 7);
    anvil_value_t *also_seven = is_signed ? anvil_const_i32(ctx, 7) : anvil_const_u32(ctx, 7);
    anvil_value_t *(*divide)(anvil_ctx_t *, anvil_value_t *, anvil_value_t *, const char *) = is_signed ? anvil_build_sdiv : anvil_build_udiv;
    anvil_value_t *(*modulo)(anvil_ctx_t *, anvil_value_t *, anvil_value_t *, const char *) = is_signed ? anvil_build_smod : anvil_build_umod;
    anvil_value_t *quotient = NULL, *remainder = NULL;
    if (shape == REMAINDER || shape == REMAINDER_THEN_QUOTIENT)
        remainder = modulo(ctx, x, seven, "remainder");
    if (shape != REMAINDER)
        quotient = divide(ctx, x, seven, "quotient");
    if (shape == QUOTIENT_THEN_REMAINDER)
        remainder = modulo(ctx, x, also_seven, "remainder");
    if (shape == REMAINDER_ELSEWHERE) {
        anvil_build_br(ctx, other);
        anvil_set_insert_point(ctx, other);
        remainder = modulo(ctx, x, also_seven, "remainder");
        anvil_build_ret(ctx, anvil_build_add(ctx, quotient, remainder, "both"));
    } else {
        anvil_build_ret(ctx, quotient && remainder ? anvil_build_add(ctx, quotient, remainder, "both") : quotient ? quotient : remainder);
    }
    anvil_pass_strength_reduce(function);
    size_t in_entry = count_divisions(entry), in_other = other ? count_divisions(other) : 0;
    char error[256] = {0};
    if (!anvil_func_verify(function, error, sizeof(error)) || in_entry != expected[shape][0] || in_other != expected[shape][1]) {
        printf("FAIL: %s shape %d: divisions %zu and %zu, expected %zu and %zu %s\n", is_signed ? "signed" : "unsigned", (int)shape, in_entry, in_other,
               expected[shape][0], expected[shape][1], error);
        failures++;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A registered backend chooses how decimal operations lower (here as calls). */
static anvil_decimal_lowering_t decimal_calls(anvil_backend_t *be, const anvil_decimal_request_t *request)
{
    (void)be;
    (void)request;
    return ANVIL_DECIMAL_LOWER_CALL;
}

int main(void)
{
    anvil_backend_ops_t priced = {0};
    priced.name = "priced";
    priced.arch = (anvil_arch_t)ARCH_PRICED;
    priced.codegen_module = no_codegen;
    priced.decimal_lowering = decimal_calls;
    priced.vector_operation_cost = priced_operation;
    priced.division_cost = priced_division;
    if (anvil_register_backend(&priced) != ANVIL_OK) {
        printf("FAIL: the priced backend is not registered\n");
        return 1;
    }
    for (int is_signed = 0; is_signed < 2; is_signed++) {
        for (int shape = QUOTIENT; shape < SHAPES; shape++)
            run_case(is_signed, (shape_t)shape);
    }
    if (failures) {
        printf("division_threshold_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("division threshold regression tests passed\n");
    return 0;
}
