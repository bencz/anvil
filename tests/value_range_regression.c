/* Value facts (src/opt/value_facts.c): bounds and bits of integer values,
 * from constants, masks, extensions, arithmetic, divisions, tables,
 * selects and loop PHIs, refined by dominating branches and switch cases;
 * the known-bits pass's rewrites on them, on every target, with
 * allocation failures. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_debug.h"
#include "anvil/anvil_opt.h"
#include "../src/opt/opt_utils.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

static const anvil_arch_t arches[] = { ANVIL_ARCH_X86_64, ANVIL_ARCH_X86,  ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
                                       ANVIL_ARCH_PPC64LE, ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH };

static bool valid(anvil_func_t *func)
{
    char error[256] = {0};
    bool ok = anvil_func_verify(func, error, sizeof(error));
    if (!ok)
        fprintf(stderr, "verifier: %s\n", error);
    return ok;
}

static size_t count_op(const anvil_func_t *func, anvil_op_t op)
{
    size_t count = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += instr->op == op;
    return count;
}

/* The value returned by the function's only return of a constant. */
static bool returns_constant(const anvil_func_t *func, int64_t expected)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        if (block->last && block->last->op == ANVIL_OP_RET && block->last->num_operands == 1) {
            const anvil_value_t *value = block->last->operands[0];
            if (value->kind != ANVIL_VAL_CONST_INT || value->data.i != expected)
                return false;
        }
    return true;
}

static anvil_func_t *make_func(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, anvil_type_t *result, anvil_type_t **params, size_t count)
{
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, result, params, count, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    return func;
}

static bool generate(anvil_module_t *module)
{
    char *assembly = NULL;
    size_t length = 0;
    bool ok = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && length > 0;
    free(assembly);
    return ok;
}

/* if (x < 0) return 0; return x / 4 + x % 8 + (x > -5): the branch makes x
 * non-negative where the arithmetic runs, so the division and remainder
 * take no sign fix-up and the compare is true. */
static void build_dominated_division(anvil_ctx_t *ctx, anvil_module_t *module)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, "dominated_division", i32, params, 1);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_block_t *negative = anvil_block_create(func, "negative");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "is.negative"), negative, body);
    anvil_set_insert_point(ctx, negative);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    anvil_set_insert_point(ctx, body);
    anvil_value_t *quotient = anvil_build_sdiv(ctx, x, anvil_const_i32(ctx, 4), "quotient");
    anvil_value_t *remainder = anvil_build_smod(ctx, x, anvil_const_i32(ctx, 8), "remainder");
    anvil_value_t *above = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, -5), "above"), i32, "above.int");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_add(ctx, quotient, remainder, "sum"), above, "total"));
}

static void test_dominated_division(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "dominated");
        build_dominated_division(ctx, module);
        anvil_func_t *func = module->funcs;
        CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "a dominating test changes the division");
        CHECK(count_op(func, ANVIL_OP_SDIV) == 0 && count_op(func, ANVIL_OP_SMOD) == 0 && count_op(func, ANVIL_OP_CMP_GT) == 0,
              "x / 4 and x % 8 of x >= 0 shift and mask; x > -5 holds");
        CHECK(generate(module), "generate the dominated division");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Implied compares: under x > 10, x > 5 and x >= 11 hold and x == 10
 * fails; under (x - '0') u< 10 as well, x u> '9' fails.  The branch on
 * the implied test goes. */
static void test_implied_compares(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "implied");
    anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = { i32, u32 };
    anvil_func_t *func = make_func(ctx, module, "implied", i32, params, 2);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_value_t *c = anvil_func_get_param(func, 1);
    anvil_block_t *above = anvil_block_create(func, "above");
    anvil_block_t *digit = anvil_block_create(func, "digit");
    anvil_block_t *other = anvil_block_create(func, "other");
    anvil_block_t *none = anvil_block_create(func, "none");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 10), "over"), above, other);
    anvil_set_insert_point(ctx, above);
    anvil_value_t *five = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 5), "over5"), i32, "a");
    anvil_value_t *eleven = anvil_build_zext(ctx, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 11), "over11"), i32, "b");
    anvil_value_t *ten = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 10), "is10"), i32, "c");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_add(ctx, five, eleven, "ab"), ten, "abc"));
    anvil_set_insert_point(ctx, other);
    anvil_value_t *offset = anvil_build_sub(ctx, c, anvil_const_u32(ctx, '0'), "offset");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, offset, anvil_const_u32(ctx, 10), "is.digit"), digit, none);
    anvil_set_insert_point(ctx, none);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    anvil_set_insert_point(ctx, digit);
    anvil_value_t *past = anvil_build_cmp_ugt(ctx, c, anvil_const_u32(ctx, '9'), "past");
    anvil_value_t *below = anvil_build_cmp_ult(ctx, c, anvil_const_u32(ctx, '0'), "below");
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_or(ctx, past, below, "outside"), i32, "outside.int"));
    CHECK(valid(func), "implied compares build verified IR");
    CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "implied compares fold");
    CHECK(count_op(func, ANVIL_OP_CMP_GE) == 0 && count_op(func, ANVIL_OP_CMP_EQ) == 0 && count_op(func, ANVIL_OP_CMP_UGT) == 0 &&
          count_op(func, ANVIL_OP_CMP_ULT) == 1 && count_op(func, ANVIL_OP_CMP_GT) == 1,
          "x > 5, x >= 11 and x == 10 under x > 10, and c u> '9' and c u< '0' under c - '0' u< 10, are constants");
    CHECK(generate(module), "generate the implied compares");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* for (i = 0; i < 100; i += 3) s += (i < 200) + (i u< 1000 as unsigned)
 * + sext(i): the counter's PHI widens, then narrows to [0, 102]; in the
 * body (i < 100) it lies in [0, 99], so both compares hold, and codegen
 * preparation makes the sign extension a zero extension. */
static void test_loop_counter(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "loop");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_func_t *func = make_func(ctx, module, "counter", i64, NULL, 0);
    anvil_block_t *entry = func->entry;
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_block_t *done = anvil_block_create(func, "done");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_value_t *s = anvil_build_phi(ctx, i64, "s");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_const_i32(ctx, 100), "more"), body, done);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *small = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, i, anvil_const_i32(ctx, 200), "small"), i64, "small.int");
    anvil_value_t *wide = anvil_build_sext(ctx, i, i64, "wide");
    anvil_value_t *next_s = anvil_build_add(ctx, anvil_build_add(ctx, s, small, "s1"), wide, "s2");
    anvil_value_t *next_i = anvil_build_add(ctx, i, anvil_const_i32(ctx, 3), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next_i, body);
    anvil_phi_add_incoming(s, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(s, next_s, body);
    anvil_set_insert_point(ctx, done);
    anvil_value_t *last = anvil_build_cmp_le(ctx, i, anvil_const_i32(ctx, 102), "last");
    anvil_build_ret(ctx, anvil_build_add(ctx, s, anvil_build_zext(ctx, last, i64, "last.int"), "result"));
    CHECK(valid(func), "the counting loop builds verified IR");
    CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "the loop counter's bounds fold");
    CHECK(count_op(func, ANVIL_OP_SEXT) == 1 && count_op(func, ANVIL_OP_ZEXT) == 0 && count_op(func, ANVIL_OP_CMP_LT) == 1 &&
          count_op(func, ANVIL_OP_CMP_LE) == 0,
          "i < 200 in the body and i <= 102 after it follow from the widened, narrowed PHI; the counter's extension stays for the loop passes");
    CHECK(anvil_opt_prepare_codegen(module) && valid(func) && count_op(func, ANVIL_OP_SEXT) == 0 && count_op(func, ANVIL_OP_ZEXT) == 1,
          "codegen preparation zero-extends the non-negative counter");
    CHECK(generate(module), "generate the counting loop");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Bounds of operations: (x & 15) * (y & 15) <= 225, (x & 0xff) u/ 16 <= 15,
 * x u% 10 u< 10, umulh(x & 0xffff, 0x10000) == 0, x * x has bit 1 clear,
 * a table of 3, 7 and 5 reads 3 to 7, a select of 4 or 9 is below 10;
 * a bound that straddles stays. */
static void test_operation_bounds(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "bounds");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *table_type = anvil_type_array(ctx, u32, 3);
    anvil_value_t *elements[] = { anvil_const_u32(ctx, 3), anvil_const_u32(ctx, 7), anvil_const_u32(ctx, 5) };
    anvil_value_t *table = anvil_module_add_global(module, "table", table_type, ANVIL_LINK_INTERNAL);
    anvil_global_set_initializer(table, anvil_const_array(ctx, u32, elements, 3));
    anvil_global_set_constant(table, true);
    anvil_type_t *params[] = { u32, u32 };
    anvil_func_t *func = make_func(ctx, module, "bounds", u32, params, 2);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_value_t *y = anvil_func_get_param(func, 1);
    anvil_value_t *low_x = anvil_build_and(ctx, x, anvil_const_u32(ctx, 15), "lx");
    anvil_value_t *low_y = anvil_build_and(ctx, y, anvil_const_u32(ctx, 15), "ly");
    anvil_value_t *product = anvil_build_mul(ctx, low_x, low_y, "product");
    anvil_value_t *t1 = anvil_build_cmp_ule(ctx, product, anvil_const_u32(ctx, 225), "t1");
    anvil_value_t *quotient = anvil_build_udiv(ctx, anvil_build_and(ctx, x, anvil_const_u32(ctx, 0xff), "byte"), anvil_const_u32(ctx, 16), "q");
    anvil_value_t *t2 = anvil_build_cmp_ule(ctx, quotient, anvil_const_u32(ctx, 15), "t2");
    anvil_value_t *t3 = anvil_build_cmp_ult(ctx, anvil_build_umod(ctx, x, anvil_const_u32(ctx, 10), "r"), anvil_const_u32(ctx, 10), "t3");
    anvil_value_t *high = anvil_build_umulh(ctx, anvil_build_and(ctx, x, anvil_const_u32(ctx, 0xffff), "half"), anvil_const_u32(ctx, 0x10000), "high");
    anvil_value_t *t4 = anvil_build_cmp_eq(ctx, high, anvil_const_u32(ctx, 0), "t4");
    anvil_value_t *square = anvil_build_mul(ctx, y, y, "square");
    anvil_value_t *t5 = anvil_build_cmp_eq(ctx, anvil_build_and(ctx, square, anvil_const_u32(ctx, 2), "bit1"), anvil_const_u32(ctx, 0), "t5");
    anvil_value_t *indices[] = { anvil_const_u32(ctx, 0), anvil_build_umod(ctx, y, anvil_const_u32(ctx, 3), "slot") };
    anvil_value_t *entry = anvil_build_load(ctx, u32, anvil_build_gep(ctx, table_type, table, indices, 2, "at"), "entry");
    anvil_value_t *t6 = anvil_build_and(ctx, anvil_build_cmp_uge(ctx, entry, anvil_const_u32(ctx, 3), "ge3"),
                                        anvil_build_cmp_ule(ctx, entry, anvil_const_u32(ctx, 7), "le7"), "t6");
    anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_eq(ctx, x, y, "same"), anvil_const_u32(ctx, 4), anvil_const_u32(ctx, 9), "chosen");
    anvil_value_t *t7 = anvil_build_cmp_ult(ctx, chosen, anvil_const_u32(ctx, 10), "t7");
    anvil_value_t *kept = anvil_build_cmp_ult(ctx, product, anvil_const_u32(ctx, 100), "kept");
    anvil_value_t *all = anvil_build_and(ctx, anvil_build_and(ctx, anvil_build_and(ctx, t1, t2, "a"), anvil_build_and(ctx, t3, t4, "b"), "ab"),
                                         anvil_build_and(ctx, anvil_build_and(ctx, t5, t6, "c"), t7, "cd"), "all");
    anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_zext(ctx, all, u32, "all.int"), anvil_build_zext(ctx, kept, u32, "kept.int"), "result"));
    CHECK(valid(func), "operation bounds build verified IR");
    CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "operation bounds fold");
    anvil_pass_dce(func);
    const anvil_value_t *result = func->entry->last->operands[0];
    const anvil_instr_t *sum = result->kind == ANVIL_VAL_INSTR ? result->data.instr : NULL;
    CHECK(sum && sum->op == ANVIL_OP_ADD && sum->operands[0]->kind == ANVIL_VAL_CONST_INT && sum->operands[0]->data.u == 1,
          "products, quotients, remainders, high products, squares, table loads and selects have the bounds their operands give");
    CHECK(count_op(func, ANVIL_OP_CMP_ULT) == 1, "a bound that straddles the threshold keeps its compare");
    CHECK(generate(module), "generate the operation bounds");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* switch (x) { case 3: return x == 3; case 5: return x < 6; default:
 * return x == 3 }: each case's block knows the selector's value; the
 * default's knows nothing of 3 (only range ends are excluded). */
static void test_switch_cases(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "switch");
    anvil_type_t *i32 = anvil_type_i32(ctx), *u8 = anvil_type_u8(ctx);
    anvil_type_t *params[] = { i32, u8 };
    anvil_func_t *func = make_func(ctx, module, "cases", i32, params, 2);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_block_t *three = anvil_block_create(func, "three");
    anvil_block_t *five = anvil_block_create(func, "five");
    anvil_block_t *other = anvil_block_create(func, "other");
    anvil_instr_t *dispatch = anvil_build_switch(ctx, x, other);
    anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 3), three);
    anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 5), five);
    anvil_set_insert_point(ctx, three);
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 3), "is3"), i32, "r3"));
    anvil_set_insert_point(ctx, five);
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 6), "below6"), i32, "r5"));
    anvil_set_insert_point(ctx, other);
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 3), "still3"), i32, "rd"));
    CHECK(valid(func), "the switch builds verified IR");
    CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "switch cases fix the selector");
    CHECK(count_op(func, ANVIL_OP_CMP_LT) == 0 && count_op(func, ANVIL_OP_CMP_EQ) == 1, "each case's block reads the selector's value");

    /* A selector of the cases 0 to 255 of a u8 with a default: the default
     * edge excludes the range ends it covers, which here leaves nothing. */
    anvil_func_t *byte = make_func(ctx, module, "byte_cases", i32, params, 2);
    anvil_value_t *b = anvil_func_get_param(byte, 1);
    anvil_block_t *low = anvil_block_create(byte, "low");
    anvil_block_t *rest = anvil_block_create(byte, "rest");
    anvil_instr_t *bytes = anvil_build_switch(ctx, b, rest);
    anvil_switch_add_case(bytes, anvil_const_u8(ctx, 0), low);
    anvil_switch_add_case(bytes, anvil_const_u8(ctx, 255), low);
    anvil_set_insert_point(ctx, low);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
    anvil_set_insert_point(ctx, rest);
    anvil_value_t *inner = anvil_build_and(ctx, anvil_build_cmp_ugt(ctx, b, anvil_const_u8(ctx, 0), "gt0"),
                                           anvil_build_cmp_ult(ctx, b, anvil_const_u8(ctx, 255), "lt255"), "inner");
    anvil_build_ret(ctx, anvil_build_zext(ctx, inner, i32, "inner.int"));
    CHECK(anvil_pass_known_bits(byte) == ANVIL_PASS_RUN_CHANGED && valid(byte) && returns_constant(byte, 1),
          "the default edge of cases at a selector's range ends narrows its range");
    CHECK(generate(module), "generate the switch cases");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* Whether `arch`'s 64-bit integers take a pair of its words. */
static bool word_pair_target(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    const anvil_arch_info_t *info = ctx ? anvil_ctx_get_arch_info(ctx) : NULL;
    bool pair = info && info->word_size < 8;
    anvil_ctx_destroy(ctx);
    return pair;
}

/* if (x < 0) { n = -x } else n = x; n / 10 + n % 10: with the negation
 * no-wrap, n is non-negative, so the signed division and remainder by 10
 * are unsigned ones (no sign fix-ups); a wrapping negation of INT_MIN
 * keeps them signed. */
static void test_unsigned_division(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++)
        for (int flagged = 0; flagged < 2; flagged++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_module_t *module = anvil_module_create(ctx, "digits");
            anvil_type_t *i32 = anvil_type_i32(ctx);
            anvil_type_t *params[] = { i32 };
            anvil_func_t *func = make_func(ctx, module, "digits", i32, params, 1);
            anvil_value_t *x = anvil_func_get_param(func, 0);
            anvil_block_t *entry = func->entry;
            anvil_block_t *negative = anvil_block_create(func, "negative");
            anvil_block_t *join = anvil_block_create(func, "join");
            anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "is.negative"), negative, join);
            anvil_set_insert_point(ctx, negative);
            anvil_value_t *negated = anvil_build_neg(ctx, x, "negated");
            CHECK(anvil_set_no_wrap(negated, flagged != 0), "an integer negation takes the no-wrap flag");
            anvil_build_br(ctx, join);
            anvil_set_insert_point(ctx, join);
            anvil_value_t *n = anvil_build_phi(ctx, i32, "n");
            anvil_phi_add_incoming(n, x, entry);
            anvil_phi_add_incoming(n, negated, negative);
            anvil_value_t *quotient = anvil_build_sdiv(ctx, n, anvil_const_i32(ctx, 10), "quotient");
            anvil_value_t *remainder = anvil_build_smod(ctx, n, anvil_const_i32(ctx, 10), "remainder");
            anvil_build_ret(ctx, anvil_build_add(ctx, quotient, remainder, "sum"));
            CHECK(valid(func), "the absolute value's digits build verified IR");
            anvil_pass_result_t result = anvil_pass_known_bits(func);
            CHECK(result != ANVIL_PASS_RUN_ERROR && valid(func), "the known-bits pass runs on the absolute value");
            bool unsigned_form = count_op(func, ANVIL_OP_SDIV) == 0 && count_op(func, ANVIL_OP_SMOD) == 0 && count_op(func, ANVIL_OP_UDIV) == 1 &&
                                 count_op(func, ANVIL_OP_UMOD) == 1;
            CHECK(unsigned_form == (flagged != 0), "a no-wrap negation makes the dividend non-negative; a wrapping one of INT_MIN does not");
            CHECK(generate(module), "generate the absolute value's digits");
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* select(x < 0, -x, x) / 10 and % 10 of an i32 x divide unsigned when the
 * negation cannot wrap: the select's arms are evaluated where it takes
 * them (x < 0 for -x).  The same select of x + 1 for x < 0 can be
 * negative and stays signed. */
static void test_select_arm_division(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++)
        for (int shape = 0; shape < 3; shape++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_module_t *module = anvil_module_create(ctx, "digits");
            anvil_type_t *i32 = anvil_type_i32(ctx);
            anvil_type_t *params[] = { i32 };
            anvil_func_t *func = make_func(ctx, module, "digits", i32, params, 1);
            anvil_value_t *x = anvil_func_get_param(func, 0);
            anvil_value_t *negative = anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "is.negative");
            anvil_value_t *arm = shape == 2 ? anvil_build_add(ctx, x, anvil_const_i32(ctx, 1), "raised") : anvil_build_neg(ctx, x, "negated");
            CHECK(anvil_set_no_wrap(arm, shape != 1), "an integer negation or sum takes the no-wrap flag");
            anvil_value_t *n = anvil_build_select(ctx, negative, arm, x, "n");
            anvil_value_t *quotient = anvil_build_sdiv(ctx, n, anvil_const_i32(ctx, 10), "quotient");
            anvil_value_t *remainder = anvil_build_smod(ctx, n, anvil_const_i32(ctx, 10), "remainder");
            anvil_build_ret(ctx, anvil_build_add(ctx, quotient, remainder, "sum"));
            CHECK(valid(func), "the selected absolute value's digits build verified IR");
            CHECK(anvil_pass_known_bits(func) != ANVIL_PASS_RUN_ERROR && valid(func), "the known-bits pass runs on the selected absolute value");
            bool unsigned_form = count_op(func, ANVIL_OP_SDIV) == 0 && count_op(func, ANVIL_OP_SMOD) == 0 && count_op(func, ANVIL_OP_UDIV) == 1 &&
                                 count_op(func, ANVIL_OP_UMOD) == 1;
            CHECK(unsigned_form == (shape == 0), "only the no-wrap negation's select is non-negative");
            CHECK(generate(module), "generate the selected absolute value's digits");
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* (x & 0xffff) + (y & 0xffff) and their product fit a u32: both become
 * no-wrap; the product of the same i32 masks can pass INT_MAX and stays
 * wrapping.  64 - cttz(x) becomes no-wrap too, and x != 0 ? 64 - cttz(x)
 * : 0 still folds to it (exact at zero as well). */
static void test_infer_no_wrap(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "no_wrap");
    for (int is_signed = 0; is_signed < 2; is_signed++) {
        anvil_type_t *type = is_signed ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
        anvil_type_t *params[] = { type, type };
        anvil_func_t *func = make_func(ctx, module, is_signed ? "signed_masks" : "unsigned_masks", type, params, 2);
        anvil_value_t *mask = is_signed ? anvil_const_i32(ctx, 0xffff) : anvil_const_u32(ctx, 0xffff);
        anvil_value_t *low_x = anvil_build_and(ctx, anvil_func_get_param(func, 0), mask, "lx");
        anvil_value_t *low_y = anvil_build_and(ctx, anvil_func_get_param(func, 1), mask, "ly");
        anvil_value_t *sum = anvil_build_add(ctx, low_x, low_y, "sum");
        anvil_value_t *product = anvil_build_mul(ctx, low_x, low_y, "product");
        anvil_build_ret(ctx, anvil_build_xor(ctx, sum, product, "result"));
        CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "masked sums take the no-wrap flag");
        CHECK(anvil_is_no_wrap(sum), "a sum of two 16-bit values fits 32 bits");
        CHECK(anvil_is_no_wrap(product) == !is_signed, "a product of two 16-bit values fits a u32, not an i32");
    }
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_func_t *count = make_func(ctx, module, "shifts", u64, &u64, 1);
    anvil_value_t *x = anvil_func_get_param(count, 0);
    anvil_value_t *left = anvil_build_sub(ctx, anvil_const_u64(ctx, 64), anvil_build_cttz(ctx, x, "zeros"), "left");
    anvil_value_t *nonzero = anvil_build_cmp_ne(ctx, x, anvil_const_u64(ctx, 0), "nonzero");
    anvil_build_ret(ctx, anvil_build_select(ctx, nonzero, left, anvil_const_u64(ctx, 0), "trips"));
    CHECK(anvil_pass_known_bits(count) == ANVIL_PASS_RUN_CHANGED && valid(count) && anvil_is_no_wrap(left), "64 - cttz(x) cannot wrap");
    CHECK(anvil_pass_const_fold(count) == ANVIL_PASS_RUN_CHANGED && valid(count) && count_op(count, ANVIL_OP_SELECT) == 0,
          "x != 0 ? 64 - cttz(x) : 0 is 64 - cttz(x): the no-wrap subtraction is exact at zero too");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* On a target whose word is 32 bits, a 64-bit compare, division,
 * remainder or multiply of values that fit the word is done in the word
 * (no register pair, no run-time call); a 64-bit target keeps it. */
static void test_narrow_to_word(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "narrow");
        anvil_type_t *u64 = anvil_type_u64(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { u64, u64, i64 };
        anvil_func_t *func = make_func(ctx, module, "narrow", u64, params, 3);
        anvil_value_t *a32 = anvil_build_and(ctx, anvil_func_get_param(func, 0), anvil_const_u64(ctx, 0xffffffffu), "a32");
        anvil_value_t *b16 = anvil_build_or(ctx, anvil_build_and(ctx, anvil_func_get_param(func, 1), anvil_const_u64(ctx, 0xffff), "b16"),
                                            anvil_const_u64(ctx, 1), "b16.odd");
        anvil_value_t *quotient = anvil_build_udiv(ctx, a32, b16, "quotient");
        anvil_value_t *remainder = anvil_build_umod(ctx, a32, b16, "remainder");
        anvil_value_t *product = anvil_build_mul(ctx, b16, b16, "product");
        anvil_value_t *below = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, a32, product, "below"), u64, "below.int");
        anvil_value_t *s = anvil_build_sext(ctx, anvil_build_trunc(ctx, anvil_func_get_param(func, 2), anvil_type_i16(ctx), "s16"), i64, "s");
        anvil_value_t *signed_quotient = anvil_build_sdiv(ctx, s, anvil_const_i64(ctx, 7), "signed.quotient");
        anvil_value_t *total = anvil_build_add(ctx, anvil_build_add(ctx, quotient, remainder, "qr"), anvil_build_add(ctx, product, below, "pb"), "total");
        anvil_build_ret(ctx, anvil_build_add(ctx, total, anvil_build_bitcast(ctx, signed_quotient, u64, "sq"), "result"));
        CHECK(valid(func), "the wide operations build verified IR");
        CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "the wide operations are rewritten");
        size_t wide = 0;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                wide += (instr->op == ANVIL_OP_UDIV || instr->op == ANVIL_OP_UMOD || instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_MUL ||
                         instr->op == ANVIL_OP_CMP_ULT) && anvil_type_bit_width(instr->operands[0]->type) == 64;
        CHECK(word_pair_target(arches[a]) ? wide == 0 : wide == 5, "operations on values that fit the word are done in it where the word is narrower");
        CHECK(generate(module), "generate the narrowed operations");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* (u64)(x & 0xffffff) << 3 and >> 2, and (i64)(i32 x) << 5 and >> 3:
 * codegen preparation marks the upper halves its facts know on a
 * word-pair target (none on a 64-bit one), and the shifts read the low
 * word alone: no OR joins the words. */
static void test_upper_halves(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *join;
    } targets[] = {
        { ANVIL_ARCH_X86, "\torl" }, { ANVIL_ARCH_PPC32, "\tor " }, { ANVIL_ARCH_S370, " OR " }, { ANVIL_ARCH_S370_XA, " OR " },
        { ANVIL_ARCH_S390, " OR " }, { ANVIL_ARCH_X86_64, NULL },
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *module = anvil_module_create(ctx, "halves");
        anvil_type_t *u64 = anvil_type_u64(ctx), *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { u64, i32 };
        anvil_func_t *func = make_func(ctx, module, "halves", u64, params, 2);
        anvil_value_t *masked = anvil_build_and(ctx, anvil_func_get_param(func, 0), anvil_const_u64(ctx, 0xffffff), "masked");
        anvil_value_t *up = anvil_build_shl(ctx, masked, anvil_const_u64(ctx, 3), "up");
        anvil_value_t *down = anvil_build_shr(ctx, masked, anvil_const_u64(ctx, 2), "down");
        anvil_value_t *wide = anvil_build_sext(ctx, anvil_func_get_param(func, 1), i64, "wide");
        anvil_value_t *signed_up = anvil_build_shl(ctx, wide, anvil_const_i64(ctx, 5), "signed.up");
        anvil_value_t *signed_down = anvil_build_sar(ctx, wide, anvil_const_i64(ctx, 3), "signed.down");
        anvil_value_t *signed_bits = anvil_build_bitcast(ctx, anvil_build_xor(ctx, signed_up, signed_down, "signed"), u64, "bits");
        anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_xor(ctx, up, down, "unsigned"), signed_bits, "mixed");
        anvil_build_ret(ctx, mixed);
        CHECK(valid(func) && anvil_opt_prepare_codegen(module), "prepare the shifts of extended values");
        const anvil_instr_t *def = masked->data.instr;
        bool pair = word_pair_target(targets[t].arch);
        CHECK(def->upper_half_zero == pair && def->upper_half_sign == pair, "a 24-bit value's upper half is zero and its lower half's sign");
        CHECK(up->data.instr->upper_half_zero == pair && up->data.instr->upper_half_sign == pair, "so is a 27-bit value's");
        CHECK(!wide->data.instr->upper_half_zero && wide->data.instr->upper_half_sign == pair, "a sign extension's upper half is its sign");
        CHECK(!signed_up->data.instr->upper_half_zero && !signed_up->data.instr->upper_half_sign, "x << 5 of a 32-bit x needs its upper half");
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        CHECK(generated, "generate the shifts of extended values");
        CHECK(!generated || !targets[t].join || !strstr(assembly, targets[t].join), "a shift of a pair with a known upper half joins no words");
        CHECK(!masked->data.instr->upper_half_zero, "the marks are cleared after code generation");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* switch (x & 3) { case 0..3: phi of 10, 20, 30, 40; default: -1 }. */
static anvil_instr_t *build_every_case(anvil_ctx_t *ctx, anvil_module_t *module, anvil_block_t **cases, anvil_block_t **other, anvil_value_t **chosen)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, "every_case", i32, params, 1);
    anvil_value_t *selector = anvil_build_and(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 3), "low");
    anvil_block_t *merge = anvil_block_create(func, "merge");
    *other = anvil_block_create(func, "other");
    anvil_instr_t *dispatch = anvil_build_switch(ctx, selector, *other);
    for (int k = 0; k < 4; k++) {
        cases[k] = anvil_block_create(func, "case");
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, k), cases[k]);
    }
    for (int k = 0; k < 4; k++) {
        anvil_set_insert_point(ctx, cases[k]);
        anvil_build_br(ctx, merge);
    }
    anvil_set_insert_point(ctx, *other);
    anvil_build_br(ctx, merge);
    anvil_set_insert_point(ctx, merge);
    *chosen = anvil_build_phi(ctx, i32, "chosen");
    for (int k = 0; k < 4; k++)
        anvil_phi_add_incoming(*chosen, anvil_const_i32(ctx, 10 * (k + 1)), cases[k]);
    anvil_phi_add_incoming(*chosen, anvil_const_i32(ctx, -1), *other);
    anvil_build_ret(ctx, *chosen);
    return dispatch;
}

/* The default edge of the switch over every value cannot be taken, so a
 * case inside the range (1) becomes the default, its compare goes, and the
 * old default block, now unreachable, goes with its PHI entry. */
static void test_switch_default_from_cases(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "every_case");
        anvil_block_t *cases[4], *other;
        anvil_value_t *chosen;
        anvil_instr_t *dispatch = build_every_case(ctx, module, cases, &other, &chosen);
        anvil_func_t *func = module->funcs;
        CHECK(valid(func), "the switch over every value builds verified IR");
        CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "a switch over every value of its selector loses its default");
        bool other_gone = true;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            other_gone = other_gone && block != other;
        CHECK(other_gone && dispatch->num_switch_cases == 3 && dispatch->true_block == cases[1] && chosen->data.instr->num_phi_incoming == 4,
              "case 1 becomes the default and the unreachable default block goes");
        CHECK(generate(module), "generate the switch over every value");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The value `func`'s first return returns. */
static const anvil_value_t *returned_value(const anvil_func_t *func)
{
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        if (block->last && block->last->op == ANVIL_OP_RET && block->last->num_operands == 1)
            return block->last->operands[0];
    return NULL;
}

/* The bits some AND of `func` with a constant clears (its constants'
 * complements, ORed). */
static uint64_t cleared_bits(const anvil_func_t *func)
{
    uint64_t cleared = 0;
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->op == ANVIL_OP_AND && instr->num_operands == 2 && instr->operands[1]->kind == ANVIL_VAL_CONST_INT)
                cleared |= ~instr->operands[1]->data.u & 0xffffffffu;
    return cleared;
}

static void run_known_bits(anvil_func_t *func, int runs)
{
    for (int run = 0; run < runs; run++)
        CHECK(anvil_pass_known_bits(func) != ANVIL_PASS_RUN_ERROR && valid(func), "the known-bits pass runs");
}

/* The function `name` (u32 x, u32 y) -> u32 of `module`, its entry the
 * insertion point. */
static anvil_func_t *binary_func(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, anvil_type_t *type)
{
    anvil_type_t *params[] = { type, type };
    return make_func(ctx, module, name, type, params, 2);
}

/* ((x >> 4) & 15) << 4 is x & 0xf0, (x >> 3) << 3 of a signed x is
 * x & ~7, a 64-bit ((x >>s 40) & 0x7fffff) << 40 is x & 0x7fffff << 40;
 * shifts by different or variable counts stay; (x & 0x7ffff) * 0x12345678 & 0xfffff
 * multiplies by 0x45678 (the factor modulo 2^20); (x | 0xff00) & 0xff
 * needs no OR; a SEXT whose sign copies only an AND with 0xff reads is a
 * ZEXT; zext(trunc x) read through & 0xff is x. */
static void test_demanded_bits(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "demanded");
        anvil_type_t *u32 = anvil_type_u32(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);

        anvil_func_t *field = binary_func(ctx, module, "field", u32);
        anvil_value_t *x = anvil_func_get_param(field, 0);
        anvil_value_t *nibble = anvil_build_and(ctx, anvil_build_shr(ctx, x, anvil_const_u32(ctx, 4), "high"), anvil_const_u32(ctx, 15), "nibble");
        anvil_value_t *placed = anvil_build_shl(ctx, nibble, anvil_const_u32(ctx, 4), "placed");
        anvil_build_ret(ctx, placed);
        CHECK(anvil_pass_known_bits(field) == ANVIL_PASS_RUN_CHANGED && valid(field), "a field shifted back is masked");
        const anvil_instr_t *mask = placed->data.instr;
        CHECK(mask->op == ANVIL_OP_AND && mask->operands[0] == x && mask->operands[1]->data.u == 0xf0, "((x >> 4) & 15) << 4 is x & 0xf0");

        anvil_func_t *cleared = binary_func(ctx, module, "cleared", i32);
        x = anvil_func_get_param(cleared, 0);
        placed = anvil_build_shl(ctx, anvil_build_sar(ctx, x, anvil_const_i32(ctx, 3), "high"), anvil_const_i32(ctx, 3), "placed");
        anvil_build_ret(ctx, placed);
        CHECK(anvil_pass_known_bits(cleared) == ANVIL_PASS_RUN_CHANGED && valid(cleared), "a shift right shifted back is masked");
        mask = placed->data.instr;
        CHECK(mask->op == ANVIL_OP_AND && mask->operands[0] == x && (mask->operands[1]->data.u & 0xffffffffu) == 0xfffffff8u,
              "(x >> 3) << 3 is x & ~7");

        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_func_t *wide_field = binary_func(ctx, module, "wide_field", i64);
        x = anvil_func_get_param(wide_field, 0);
        anvil_value_t *high = anvil_build_and(ctx, anvil_build_sar(ctx, x, anvil_const_i64(ctx, 40), "high"), anvil_const_i64(ctx, 0x7fffff), "masked");
        placed = anvil_build_shl(ctx, high, anvil_const_i64(ctx, 40), "placed");
        anvil_build_ret(ctx, placed);
        CHECK(anvil_pass_known_bits(wide_field) == ANVIL_PASS_RUN_CHANGED && valid(wide_field), "a 64-bit masked field shifted back is masked");
        mask = placed->data.instr;
        CHECK(mask->op == ANVIL_OP_AND && mask->operands[0] == x && mask->operands[1]->data.u == 0x7fffff0000000000ull,
              "((x >>s 40) & 0x7fffff) << 40 is x & 0x7fffff0000000000 (the mask's bits past 64 drop)");

        anvil_func_t *apart = binary_func(ctx, module, "apart", u64);
        x = anvil_func_get_param(apart, 0);
        anvil_value_t *other = anvil_build_shl(ctx, anvil_build_shr(ctx, x, anvil_const_u64(ctx, 3), "high"), anvil_const_u64(ctx, 4), "other");
        anvil_build_ret(ctx, other);
        anvil_pass_known_bits(apart);
        CHECK(valid(apart) && other->data.instr->op == ANVIL_OP_SHL, "(x >> 3) << 4 stays a shift");

        anvil_func_t *variable = binary_func(ctx, module, "variable", u32);
        x = anvil_func_get_param(variable, 0);
        anvil_value_t *amount = anvil_build_and(ctx, x, anvil_const_u32(ctx, 7), "amount");
        anvil_value_t *by_value = anvil_build_shl(ctx, anvil_build_shr(ctx, x, amount, "high"), amount, "by_value");
        anvil_build_ret(ctx, by_value);
        anvil_pass_known_bits(variable);
        CHECK(valid(variable) && by_value->data.instr->op == ANVIL_OP_SHL, "a shift by a variable count stays a shift");

        anvil_func_t *scaled = binary_func(ctx, module, "scaled", u32);
        x = anvil_func_get_param(scaled, 0);
        anvil_value_t *low = anvil_build_and(ctx, x, anvil_const_u32(ctx, 0x7ffff), "low");
        anvil_value_t *product = anvil_build_mul(ctx, low, anvil_const_u32(ctx, 0x12345678u), "product");
        anvil_build_ret(ctx, anvil_build_and(ctx, product, anvil_const_u32(ctx, 0xfffff), "field"));
        CHECK(anvil_pass_known_bits(scaled) == ANVIL_PASS_RUN_CHANGED && valid(scaled), "a product read in 20 bits is rewritten");
        CHECK(product->data.instr->operands[1]->data.u == 0x45678, "the factor is reduced modulo 2^20");

        anvil_func_t *byte = binary_func(ctx, module, "byte", u32);
        x = anvil_func_get_param(byte, 0);
        anvil_value_t *raised = anvil_build_or(ctx, x, anvil_const_u32(ctx, 0xff00), "raised");
        anvil_value_t *kept = anvil_build_and(ctx, raised, anvil_const_u32(ctx, 0xff), "kept");
        anvil_build_ret(ctx, kept);
        CHECK(anvil_pass_known_bits(byte) == ANVIL_PASS_RUN_CHANGED && valid(byte) && kept->data.instr->operands[0] == x,
              "an OR of bits nothing reads is its operand");

        anvil_type_t *params[] = { i32, i64 };
        anvil_func_t *widened = make_func(ctx, module, "widened", i64, params, 2);
        anvil_value_t *wide = anvil_build_sext(ctx, anvil_func_get_param(widened, 0), i64, "wide");
        anvil_value_t *sum = anvil_build_add(ctx, wide, anvil_func_get_param(widened, 1), "sum");
        anvil_value_t *narrow = anvil_build_trunc(ctx, anvil_func_get_param(widened, 1), i32, "narrow");
        anvil_value_t *back = anvil_build_zext(ctx, narrow, i64, "back");
        anvil_value_t *both = anvil_build_xor(ctx, sum, back, "both");
        anvil_build_ret(ctx, anvil_build_and(ctx, both, anvil_const_i64(ctx, 0xff), "byte"));
        CHECK(anvil_pass_known_bits(widened) == ANVIL_PASS_RUN_CHANGED && valid(widened), "extensions read in one byte are rewritten");
        CHECK(anvil_pass_known_bits(widened) == ANVIL_PASS_RUN_CHANGED && valid(widened), "the sign extension changes in the next run");
        CHECK(wide->data.instr->op == ANVIL_OP_ZEXT, "a sign extension whose high bits nothing reads is a zero extension");
        CHECK(both->data.instr->operands[1] == anvil_func_get_param(widened, 1), "zext(trunc y) read in one byte is y");
        CHECK(generate(module), "generate the demanded-bits rewrites");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Two operands that both fix a bit keep it fixed: (a & ~1) & (b & ~1)
 * keeps one mask of bit 0, (a & 0xfffefffe) & (b & 0xfffdfffe) its masks
 * of bits 0, 16 and 17, (a | 1) | (b | 1) one OR of bit 0; and
 * u = y & ~1, w = u & p, v = w & 0xfe, v << 24 keeps a mask of bit 0 (the
 * redirect of v relies on w's bit 0). */
static void test_mutual_facts(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "mutual");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_func_t *both = binary_func(ctx, module, "both", u32);
        anvil_value_t *left = anvil_build_and(ctx, anvil_func_get_param(both, 0), anvil_const_u32(ctx, 0xfffffffeu), "left");
        anvil_value_t *right = anvil_build_and(ctx, anvil_func_get_param(both, 1), anvil_const_u32(ctx, 0xfffffffeu), "right");
        anvil_build_ret(ctx, anvil_build_and(ctx, left, right, "both"));
        run_known_bits(both, 3);
        CHECK(cleared_bits(both) & 1, "(a & ~1) & (b & ~1) keeps bit 0 clear");

        anvil_func_t *masks = binary_func(ctx, module, "masks", u32);
        left = anvil_build_and(ctx, anvil_func_get_param(masks, 0), anvil_const_u32(ctx, 0xfffefffeu), "left");
        right = anvil_build_and(ctx, anvil_func_get_param(masks, 1), anvil_const_u32(ctx, 0xfffdfffeu), "right");
        anvil_build_ret(ctx, anvil_build_and(ctx, left, right, "masks"));
        run_known_bits(masks, 3);
        CHECK((cleared_bits(masks) & 0x30001u) == 0x30001u, "(a & 0xfffefffe) & (b & 0xfffdfffe) keeps bits 0, 16 and 17 clear");

        anvil_func_t *ones = binary_func(ctx, module, "ones", u32);
        left = anvil_build_or(ctx, anvil_func_get_param(ones, 0), anvil_const_u32(ctx, 1), "left");
        right = anvil_build_or(ctx, anvil_func_get_param(ones, 1), anvil_const_u32(ctx, 1), "right");
        anvil_build_ret(ctx, anvil_build_or(ctx, left, right, "ones"));
        run_known_bits(ones, 3);
        size_t set = 0;
        for (const anvil_instr_t *instr = ones->entry->first; instr; instr = instr->next)
            set += instr->op == ANVIL_OP_OR && instr->operands[1]->kind == ANVIL_VAL_CONST_INT && (instr->operands[1]->data.u & 1);
        CHECK(set >= 1, "(a | 1) | (b | 1) keeps bit 0 set");

        anvil_func_t *chain = binary_func(ctx, module, "chain", u32);
        anvil_value_t *u = anvil_build_and(ctx, anvil_func_get_param(chain, 0), anvil_const_u32(ctx, 0xfffffffeu), "u");
        anvil_value_t *w = anvil_build_and(ctx, u, anvil_func_get_param(chain, 1), "w");
        anvil_value_t *v = anvil_build_and(ctx, w, anvil_const_u32(ctx, 0xfe), "v");
        anvil_build_ret(ctx, anvil_build_shl(ctx, v, anvil_const_u32(ctx, 24), "top"));
        run_known_bits(chain, 3);
        CHECK(cleared_bits(chain) & 1, "a redirect relying on a value's bit 0 keeps that bit clear");
        CHECK(generate(module), "generate the mutual facts");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A no-wrap reader reads its operands whole: w = x & 0xffffffff read by
 * an exact truncation and a 16-bit one stays w, and m = x | 0x100 read by
 * a no-wrap add whose low byte alone is read stays m. */
static void test_no_wrap_readers(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "flags");
        anvil_type_t *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx), *u16 = anvil_type_u16(ctx);
        anvil_type_t *params[] = { u64 };
        anvil_func_t *exact = make_func(ctx, module, "exact", u32, params, 1);
        anvil_value_t *w = anvil_build_and(ctx, anvil_func_get_param(exact, 0), anvil_const_u64(ctx, 0xffffffffu), "w");
        anvil_value_t *t = anvil_build_trunc(ctx, w, u32, "t");
        anvil_set_no_wrap(t, true);
        anvil_value_t *low = anvil_build_zext(ctx, anvil_build_trunc(ctx, w, u16, "low"), u32, "low.int");
        anvil_build_ret(ctx, anvil_build_add(ctx, t, low, "sum"));
        run_known_bits(exact, 2);
        CHECK(t->data.instr->operands[0] == w, "an exact truncation keeps reading the masked value");

        anvil_func_t *added = binary_func(ctx, module, "added", u32);
        anvil_value_t *m = anvil_build_or(ctx, anvil_func_get_param(added, 0), anvil_const_u32(ctx, 0x100), "m");
        anvil_value_t *s = anvil_build_add(ctx, m, anvil_const_u32(ctx, 1), "s");
        anvil_set_no_wrap(s, true);
        anvil_build_ret(ctx, anvil_build_and(ctx, s, anvil_const_u32(ctx, 0xff), "byte"));
        run_known_bits(added, 2);
        CHECK(s->data.instr->operands[0] == m && s->data.instr->operands[1]->data.u == 1, "a no-wrap add keeps its operands whole");
        CHECK(generate(module), "generate the no-wrap readers");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Truncations to i1 stay as they are: no operation narrows to i1. */
static void test_boolean_truncations(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "booleans");
        anvil_type_t *u32 = anvil_type_u32(ctx), *i1 = anvil_type_i1(ctx);
        anvil_type_t *params[] = { i1, u32 };
        anvil_func_t *func = make_func(ctx, module, "booleans", u32, params, 2);
        anvil_value_t *product = anvil_build_mul(ctx, anvil_build_zext(ctx, anvil_func_get_param(func, 0), u32, "bit"), anvil_func_get_param(func, 1), "product");
        anvil_value_t *odd = anvil_build_trunc(ctx, product, i1, "odd");
        anvil_value_t *next = anvil_build_trunc(ctx, anvil_build_add(ctx, anvil_func_get_param(func, 1), anvil_const_u32(ctx, 1), "next"), i1, "next.odd");
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_xor(ctx, odd, next, "either"), u32, "result"));
        CHECK(valid(func), "boolean truncations build verified IR");
        run_known_bits(func, 2);
        CHECK(generate(module), "generate the boolean truncations");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Constants keep the bits their readers observe in the form the target
 * takes: (x ^ 0x12345) & 0xfff and (x - 0x12345) & 0xfff use 0x345,
 * (x | 0x10f0) & 0xff an OR whose low byte is 0xf0, and t = x & 7 read
 * in bits 0, 2 and 3 keeps a mask the target takes as an immediate when
 * 7 is one (ARM64: 5 is no bitmask immediate). */
static void test_constant_forms(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "constants");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        static const anvil_op_t ops[] = { ANVIL_OP_XOR, ANVIL_OP_SUB };
        for (size_t o = 0; o < 2; o++) {
            anvil_func_t *func = binary_func(ctx, module, o ? "sub" : "xor", u32);
            anvil_value_t *x = anvil_func_get_param(func, 0);
            anvil_value_t *k = anvil_const_u32(ctx, 0x12345);
            anvil_value_t *changed = ops[o] == ANVIL_OP_XOR ? anvil_build_xor(ctx, x, k, "changed") : anvil_build_sub(ctx, x, k, "changed");
            anvil_build_ret(ctx, anvil_build_and(ctx, changed, anvil_const_u32(ctx, 0xfff), "low"));
            run_known_bits(func, 2);
            CHECK(changed->data.instr->operands[1]->data.u == 0x345, "a constant read in 12 bits keeps those bits");
        }
        anvil_func_t *raise = binary_func(ctx, module, "raise", u32);
        anvil_value_t *raised = anvil_build_or(ctx, anvil_func_get_param(raise, 0), anvil_const_u32(ctx, 0x10f0), "raised");
        anvil_build_ret(ctx, anvil_build_and(ctx, raised, anvil_const_u32(ctx, 0xff), "byte"));
        run_known_bits(raise, 2);
        uint64_t constant = raised->data.instr->operands[1]->data.u;
        CHECK((constant & 0xff) == 0xf0 && anvil_ctx_operation_immediate(ctx, ANVIL_OP_OR, (int32_t)(uint32_t)constant, 32) ==
                                               (anvil_ctx_operation_immediate(ctx, ANVIL_OP_OR, 0xf0, 32) ||
                                                anvil_ctx_operation_immediate(ctx, ANVIL_OP_OR, -16, 32)),
              "an OR's constant keeps its low byte, in a form the target takes when one is");

        anvil_func_t *fields = binary_func(ctx, module, "fields", u32);
        anvil_value_t *t = anvil_build_and(ctx, anvil_func_get_param(fields, 0), anvil_const_u32(ctx, 7), "t");
        anvil_value_t *bit = anvil_build_and(ctx, t, anvil_const_u32(ctx, 1), "bit");
        anvil_value_t *pair = anvil_build_and(ctx, anvil_build_shr(ctx, t, anvil_const_u32(ctx, 2), "high"), anvil_const_u32(ctx, 3), "pair");
        anvil_build_ret(ctx, anvil_build_add(ctx, bit, pair, "sum"));
        run_known_bits(fields, 2);
        int64_t mask = (int64_t)t->data.instr->operands[1]->data.u;
        CHECK(!anvil_ctx_operation_immediate(ctx, ANVIL_OP_AND, 7, 32) || anvil_ctx_operation_immediate(ctx, ANVIL_OP_AND, mask, 32),
              "a mask the target takes as an immediate stays one");
        CHECK(arches[a] != ANVIL_ARCH_ARM64 || mask == 7, "ARM64 keeps x & 7 (5 is no bitmask immediate)");
        CHECK(generate(module), "generate the constant forms");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* ((x sar 4) & 15) << 4 is x & 0xf0 as well; s = phi(0, s + (x | 0x100))
 * read through & 0xff needs no OR (the demand crosses the loop PHI). */
static void test_demand_shapes(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "shapes");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx);
        anvil_func_t *field = binary_func(ctx, module, "field", i32);
        anvil_value_t *x = anvil_func_get_param(field, 0);
        anvil_value_t *nibble = anvil_build_and(ctx, anvil_build_sar(ctx, x, anvil_const_i32(ctx, 4), "high"), anvil_const_i32(ctx, 15), "nibble");
        anvil_value_t *placed = anvil_build_shl(ctx, nibble, anvil_const_i32(ctx, 4), "placed");
        anvil_build_ret(ctx, placed);
        run_known_bits(field, 1);
        CHECK(placed->data.instr->op == ANVIL_OP_AND && placed->data.instr->operands[0] == x && placed->data.instr->operands[1]->data.u == 0xf0,
              "((x sar 4) & 15) << 4 is x & 0xf0");

        anvil_func_t *loop = binary_func(ctx, module, "loop", u32);
        anvil_block_t *entry = loop->entry;
        anvil_block_t *body = anvil_block_create(loop, "body");
        anvil_block_t *done = anvil_block_create(loop, "done");
        anvil_build_br(ctx, body);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *i = anvil_build_phi(ctx, u32, "i");
        anvil_value_t *s = anvil_build_phi(ctx, u32, "s");
        anvil_value_t *raised = anvil_build_or(ctx, anvil_func_get_param(loop, 0), anvil_const_u32(ctx, 0x100), "raised");
        anvil_value_t *next_s = anvil_build_add(ctx, s, raised, "s.next");
        anvil_value_t *next_i = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "i.next");
        anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), entry);
        anvil_phi_add_incoming(i, next_i, body);
        anvil_phi_add_incoming(s, anvil_const_u32(ctx, 0), entry);
        anvil_phi_add_incoming(s, next_s, body);
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, next_i, anvil_func_get_param(loop, 1), "more"), body, done);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_build_and(ctx, next_s, anvil_const_u32(ctx, 0xff), "byte"));
        CHECK(valid(loop), "the loop builds verified IR");
        run_known_bits(loop, 2);
        CHECK(next_s->data.instr->operands[1] == anvil_func_get_param(loop, 0), "an OR of bits the loop never reads is its operand");
        CHECK(generate(module), "generate the demand shapes");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* short factorial(short n) { return n <= 1 ? 1 : n * factorial(n - 1); }
 * as C promotes it: the i32 product of two sign extensions joins 1 in an
 * i32 PHI that only a truncation to i16 reads. */
static anvil_func_t *build_promoted_factorial(anvil_ctx_t *ctx, anvil_module_t *module)
{
    anvil_type_t *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *one[] = { i16 };
    anvil_func_t *factorial = make_func(ctx, module, "factorial", i16, one, 1);
    anvil_value_t *n = anvil_func_get_param(factorial, 0);
    anvil_block_t *entry = factorial->entry;
    anvil_block_t *recurse = anvil_block_create(factorial, "recurse");
    anvil_block_t *join = anvil_block_create(factorial, "join");
    anvil_build_br_cond(ctx, anvil_build_cmp_le(ctx, n, anvil_const_i16(ctx, 1), "small"), join, recurse);
    anvil_set_insert_point(ctx, recurse);
    anvil_value_t *less = anvil_build_trunc(ctx, anvil_build_sub(ctx, anvil_build_sext(ctx, n, i32, "n.int"), anvil_const_i32(ctx, 1), "n.less"), i16,
                                            "n.short");
    anvil_value_t *args[] = { less };
    anvil_value_t *inner = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(factorial), args, 1, "inner", &inner) && inner, "build the recursive call");
    anvil_value_t *product = anvil_build_mul(ctx, anvil_build_sext(ctx, n, i32, "n.wide"), anvil_build_sext(ctx, inner, i32, "inner.wide"), "product");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *result = anvil_build_phi(ctx, i32, "result");
    anvil_phi_add_incoming(result, anvil_const_i32(ctx, 1), entry);
    anvil_phi_add_incoming(result, product, recurse);
    anvil_build_ret(ctx, anvil_build_trunc(ctx, result, i16, "result.short"));
    return factorial;
}

/* The promoted factorial (build_promoted_factorial): its PHI and product
 * compute in 16 bits.  A loop's u64 sum s = phi(0, s + zext(i) * 3)
 * returned as a u32 computes in 32 bits; read whole as well, it stays
 * 64-bit. */
static void test_narrow_webs(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "webs");
        anvil_type_t *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
        anvil_func_t *factorial = build_promoted_factorial(ctx, module);
        CHECK(valid(factorial), "the promoted factorial builds verified IR");
        run_known_bits(factorial, 2);
        CHECK(anvil_pass_dce(factorial) != ANVIL_PASS_RUN_ERROR && valid(factorial), "dead code goes");
        const anvil_value_t *returned = returned_value(factorial);
        CHECK(returned && returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == ANVIL_OP_PHI, "the factorial returns a 16-bit PHI");
        CHECK(count_op(factorial, ANVIL_OP_MUL) == 1 && count_op(factorial, ANVIL_OP_SEXT) == 0 && count_op(factorial, ANVIL_OP_TRUNC) == 0,
              "its product is a 16-bit multiply of n and the call");

        for (int read_whole = 0; read_whole < 2; read_whole++) {
            anvil_type_t *params[] = { u32, u64 };
            anvil_func_t *sum = make_func(ctx, module, read_whole ? "sum.whole" : "sum", u32, params, 2);
            anvil_block_t *start = sum->entry;
            anvil_block_t *body = anvil_block_create(sum, "body");
            anvil_block_t *done = anvil_block_create(sum, "done");
            anvil_build_br(ctx, body);
            anvil_set_insert_point(ctx, body);
            anvil_value_t *i = anvil_build_phi(ctx, u32, "i");
            anvil_value_t *s = anvil_build_phi(ctx, u64, "s");
            anvil_value_t *term = anvil_build_mul(ctx, anvil_build_zext(ctx, i, u64, "i.wide"), anvil_const_u64(ctx, 3), "term");
            anvil_value_t *next_s = anvil_build_add(ctx, s, term, "s.next");
            anvil_value_t *next_i = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "i.next");
            anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), start);
            anvil_phi_add_incoming(i, next_i, body);
            anvil_phi_add_incoming(s, anvil_const_u64(ctx, 0), start);
            anvil_phi_add_incoming(s, next_s, body);
            anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, next_i, anvil_func_get_param(sum, 0), "more"), body, done);
            anvil_set_insert_point(ctx, done);
            anvil_value_t *low = anvil_build_trunc(ctx, next_s, u32, "low");
            if (read_whole)
                low = anvil_build_add(ctx, low, anvil_build_trunc(ctx, anvil_build_udiv(ctx, next_s, anvil_func_get_param(sum, 1), "scaled"), u32, "q"), "both");
            anvil_build_ret(ctx, low);
            CHECK(valid(sum), "the loop sum builds verified IR");
            run_known_bits(sum, 2);
            CHECK(anvil_pass_dce(sum) != ANVIL_PASS_RUN_ERROR && valid(sum), "dead code goes");
            size_t wide = 0;
            for (const anvil_block_t *block = sum->blocks; block; block = block->next)
                for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
                    wide += instr->parent && instr->result && instr->op != ANVIL_OP_UDIV && anvil_type_bit_width(instr->result->type) == 64;
            CHECK(read_whole ? wide > 0 : wide == 0, "a loop sum only its low word is read of computes in that word");
        }
        CHECK(generate(module), "generate the narrowed webs");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Two webs where the first narrows an operand the second computes: with
 * the blocks laid out entry, late, early (early dominating late)
 *     early: m = add i64 (sext a), (sext b); t = trunc m to i32; br late
 *     late: a2 = add i32 t, (sext r); ret trunc a2 to i16
 * the web of a2 (seen first) truncates t to 16 bits, and the web of m
 * would erase t, which that truncation still reads: it stays. */
static void test_web_reading_narrowed(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "web_order");
        anvil_type_t *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i32, i32, i16 };
        anvil_func_t *func = make_func(ctx, module, "order", i16, params, 3);
        anvil_block_t *late = anvil_block_create(func, "late"), *early = anvil_block_create(func, "early");
        anvil_build_br(ctx, early);
        anvil_set_insert_point(ctx, early);
        anvil_value_t *m = anvil_build_add(ctx, anvil_build_sext(ctx, anvil_func_get_param(func, 0), i64, "a.wide"),
                                           anvil_build_sext(ctx, anvil_func_get_param(func, 1), i64, "b.wide"), "m");
        anvil_value_t *t = anvil_build_trunc(ctx, m, i32, "t");
        anvil_build_br(ctx, late);
        anvil_set_insert_point(ctx, late);
        anvil_value_t *sum = anvil_build_add(ctx, t, anvil_build_sext(ctx, anvil_func_get_param(func, 2), i32, "r.wide"), "a2");
        anvil_build_ret(ctx, anvil_build_trunc(ctx, sum, i16, "t2"));
        CHECK(valid(func), "the two webs build verified IR");
        run_known_bits(func, 2);
        CHECK(generate(module), "generate the two webs");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A web's truncation to its narrow width in the other signedness becomes a
 * bitcast of the narrow value, which drops the truncation's exact flag:
 *     m = add i64 (sext a), (sext b); t1 = trunc exact m to i32;
 *     t2 = trunc exact m to u32; ret bitcast(t1, u32) ^ t2
 * verifies after the pass and prints. */
static void test_web_exact_truncations(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "web_exact");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i32, i32 };
        anvil_func_t *func = make_func(ctx, module, "exact", u32, params, 2);
        anvil_value_t *m = anvil_build_add(ctx, anvil_build_sext(ctx, anvil_func_get_param(func, 0), i64, "a.wide"),
                                           anvil_build_sext(ctx, anvil_func_get_param(func, 1), i64, "b.wide"), "m");
        anvil_value_t *t1 = anvil_build_trunc(ctx, m, i32, "t1"), *t2 = anvil_build_trunc(ctx, m, u32, "t2");
        anvil_set_no_wrap(t1, true);
        anvil_set_no_wrap(t2, true);
        anvil_build_ret(ctx, anvil_build_xor(ctx, anvil_build_bitcast(ctx, t1, u32, "t1.bits"), t2, "both"));
        CHECK(valid(func), "the exact truncations build verified IR");
        run_known_bits(func, 2);
        CHECK(generate(module), "generate the exact truncations");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* trunc(zext a * zext b + c) to u16 of u8 a, b is computed in 16 bits: its
 * operands are extensions; trunc((x & 0xffff) + (y | 256) * 3) to u32 of
 * u64 x, y is computed in 32 bits where 64 bits are a register pair (its
 * four operations truncate two operands from outside), and in 64 bits
 * where they are a word (it would drop no extension). */
static void test_narrow_under_trunc(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "narrow");
        anvil_type_t *u8 = anvil_type_u8(ctx), *u16 = anvil_type_u16(ctx), *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
        anvil_type_t *bytes[] = { u8, u8 };
        anvil_func_t *small = make_func(ctx, module, "small", u16, bytes, 2);
        anvil_value_t *product = anvil_build_mul(ctx, anvil_build_zext(ctx, anvil_func_get_param(small, 0), u32, "a"),
                                                 anvil_build_zext(ctx, anvil_func_get_param(small, 1), u32, "b"), "product");
        anvil_value_t *sum = anvil_build_add(ctx, product, anvil_const_u32(ctx, 0x12345), "sum");
        anvil_value_t *result = anvil_build_trunc(ctx, sum, u16, "result");
        anvil_build_ret(ctx, result);
        for (int run = 0; run < 3; run++)
            CHECK(anvil_pass_known_bits(small) != ANVIL_PASS_RUN_ERROR && anvil_pass_dce(small) != ANVIL_PASS_RUN_ERROR && valid(small),
                  "operations under a truncation narrow");
        size_t wide = 0;
        for (const anvil_instr_t *instr = small->entry->first; instr; instr = instr->next)
            wide += instr->result && anvil_type_bit_width(instr->result->type) == 32;
        const anvil_value_t *returned = returned_value(small);
        (void)result;
        CHECK(wide == 0 && returned && returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == ANVIL_OP_ADD &&
                  returned->data.instr->operands[1]->data.u == 0x2345,
              "the product and the sum of byte extensions are 16-bit");

        anvil_type_t *pair[] = { u64, u64 };
        anvil_func_t *words = make_func(ctx, module, "words", u32, pair, 2);
        anvil_value_t *masked = anvil_build_and(ctx, anvil_func_get_param(words, 0), anvil_const_u64(ctx, 0xffff), "masked");
        anvil_value_t *tripled = anvil_build_mul(ctx, anvil_build_or(ctx, anvil_func_get_param(words, 1), anvil_const_u64(ctx, 256), "raised"),
                                                 anvil_const_u64(ctx, 3), "tripled");
        anvil_value_t *total = anvil_build_trunc(ctx, anvil_build_add(ctx, masked, tripled, "total"), u32, "low");
        anvil_build_ret(ctx, total);
        CHECK(anvil_pass_known_bits(words) != ANVIL_PASS_RUN_ERROR && valid(words), "the pass runs on a truncated 64-bit sum");
        returned = returned_value(words);
        (void)total;
        bool pair_target = anvil_ctx_get_arch_info(ctx)->word_size < 8;
        CHECK(returned->kind == ANVIL_VAL_INSTR && returned->data.instr->op == (pair_target ? ANVIL_OP_ADD : ANVIL_OP_TRUNC),
              "a 64-bit sum read in 32 bits is computed in 32 bits on a word-pair target only");
        CHECK(generate(module), "generate the narrowed operations");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* c >= lo branching to a block that tests c <= hi, both reaching `out` on
 * failure, and `in` on success: the two-block range test of `if (c >= lo
 * && c <= hi)`.  Returns the block that branches on c <= hi. */
static anvil_block_t *build_chained_range(anvil_ctx_t *ctx, anvil_func_t *func, anvil_value_t *c, int32_t low, int32_t high, anvil_block_t *in,
                                          anvil_block_t *out, const char *name)
{
    anvil_block_t *upper = anvil_block_create(func, name);
    anvil_build_br_cond(ctx, anvil_build_cmp_ge(ctx, c, anvil_const_i32(ctx, low), "low"), upper, out);
    anvil_set_insert_point(ctx, upper);
    anvil_build_br_cond(ctx, anvil_build_cmp_le(ctx, c, anvil_const_i32(ctx, high), "high"), in, out);
    return upper;
}

/* The CFG pass, strength reduction and dead code removal, until neither
 * of the first two changes (the optimizer's fixpoint over them). */
static bool reduce_chains(anvil_func_t *func)
{
    for (int round = 0; round < 6; round++) {
        anvil_pass_result_t cfg = anvil_pass_simplify_cfg(func);
        anvil_pass_result_t reduced = anvil_pass_strength_reduce(func);
        if (cfg == ANVIL_PASS_RUN_ERROR || reduced == ANVIL_PASS_RUN_ERROR || anvil_pass_dce(func) == ANVIL_PASS_RUN_ERROR || !valid(func))
            return false;
        if (cfg == ANVIL_PASS_RUN_UNCHANGED && reduced == ANVIL_PASS_RUN_UNCHANGED)
            return true;
    }
    return false;
}

/* if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return 1;
 * if (c >= '0' && c <= '9') return 2; return 0, as chains of branches:
 * each pair of tests becomes one unsigned compare, and the letters' two
 * ranges, one bit apart, become one, (c & ~32) - 'A' u<= 25. */
static void test_range_chains(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "chains");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = make_func(ctx, module, "classify", i32, params, 1);
        anvil_value_t *c = anvil_func_get_param(func, 0);
        anvil_block_t *letter = anvil_block_create(func, "letter");
        anvil_block_t *upper = anvil_block_create(func, "upper");
        anvil_block_t *digits = anvil_block_create(func, "digits");
        anvil_block_t *digit = anvil_block_create(func, "digit");
        anvil_block_t *none = anvil_block_create(func, "none");
        build_chained_range(ctx, func, c, 'a', 'z', letter, upper, "lower.high");
        anvil_set_insert_point(ctx, upper);
        build_chained_range(ctx, func, c, 'A', 'Z', letter, digits, "upper.high");
        anvil_set_insert_point(ctx, digits);
        build_chained_range(ctx, func, c, '0', '9', digit, none, "digit.high");
        anvil_set_insert_point(ctx, letter);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, digit);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        anvil_set_insert_point(ctx, none);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        CHECK(valid(func), "range chains build verified IR");
        CHECK(reduce_chains(func), "range chains reduce to a fixpoint");
        CHECK(count_op(func, ANVIL_OP_BR_COND) == 2 && count_op(func, ANVIL_OP_CMP_ULE) == 2 && count_op(func, ANVIL_OP_CMP_GE) == 0 &&
              count_op(func, ANVIL_OP_CMP_LE) == 0 && count_op(func, ANVIL_OP_AND) == 1,
              "the letters and the digits are one unsigned compare each, the letters' through c & ~32");
        CHECK(generate(module), "generate the range chains");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* if (x < 1000 || x > 4000000000) return 7; return x, x unsigned, chained:
 * one compare, (x - 1000) u> 3999999000.  i < n && i < 100 (two values)
 * stays two branches. */
static void test_outside_and_unrelated_chains(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "outside");
        anvil_type_t *u32 = anvil_type_u32(ctx), *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { u32 };
        anvil_func_t *func = make_func(ctx, module, "outside", u32, params, 1);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_block_t *high = anvil_block_create(func, "high");
        anvil_block_t *out = anvil_block_create(func, "out");
        anvil_block_t *in = anvil_block_create(func, "in");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, x, anvil_const_u32(ctx, 1000), "below"), out, high);
        anvil_set_insert_point(ctx, high);
        anvil_build_br_cond(ctx, anvil_build_cmp_ugt(ctx, x, anvil_const_u32(ctx, 4000000000u), "above"), out, in);
        anvil_set_insert_point(ctx, out);
        anvil_build_ret(ctx, anvil_const_u32(ctx, 7));
        anvil_set_insert_point(ctx, in);
        anvil_build_ret(ctx, x);
        anvil_type_t *pair[] = { i32, i32 };
        anvil_func_t *unrelated = make_func(ctx, module, "unrelated", i32, pair, 2);
        anvil_value_t *i = anvil_func_get_param(unrelated, 0), *n = anvil_func_get_param(unrelated, 1);
        anvil_block_t *second = anvil_block_create(unrelated, "second");
        anvil_block_t *body = anvil_block_create(unrelated, "body");
        anvil_block_t *done = anvil_block_create(unrelated, "done");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "below.n"), second, done);
        anvil_set_insert_point(ctx, second);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_const_i32(ctx, 100), "below.100"), body, done);
        anvil_set_insert_point(ctx, body);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        CHECK(valid(func) && valid(unrelated), "outside and unrelated chains build verified IR");
        CHECK(reduce_chains(func) && reduce_chains(unrelated), "outside and unrelated chains reduce to a fixpoint");
        CHECK(count_op(func, ANVIL_OP_BR_COND) == 1 && count_op(func, ANVIL_OP_CMP_UGT) == 1 && count_op(func, ANVIL_OP_CMP_ULT) == 0,
              "x < 1000 || x > 4000000000 is one unsigned compare");
        CHECK(count_op(unrelated, ANVIL_OP_BR_COND) == 2 && count_op(unrelated, ANVIL_OP_AND) == 0, "tests of two values stay two branches");
        CHECK(generate(module), "generate the outside and unrelated chains");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* if (x > 10) g(); else h(); if (x > 5) k(): from g's block x > 5 holds,
 * so that edge goes straight to k's call; from h's it is still tested. */
static void test_ranged_threading(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "threading");
        anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
        anvil_func_t *callee = anvil_func_declare(module, "effect", anvil_type_func(ctx, void_type, &i32, 1, false));
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = make_func(ctx, module, "decided", void_type, params, 1);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_block_t *over = anvil_block_create(func, "over");
        anvil_block_t *under = anvil_block_create(func, "under");
        anvil_block_t *join = anvil_block_create(func, "join");
        anvil_block_t *then = anvil_block_create(func, "then");
        anvil_block_t *end = anvil_block_create(func, "end");
        anvil_value_t *target = anvil_func_get_value(callee);
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 10), "over10"), over, under);
        anvil_set_insert_point(ctx, over);
        anvil_value_t *one[] = { anvil_const_i32(ctx, 1) };
        anvil_build_call_checked(ctx, target, one, 1, "", NULL);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, under);
        anvil_value_t *two[] = { anvil_const_i32(ctx, 2) };
        anvil_build_call_checked(ctx, target, two, 1, "", NULL);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 5), "over5"), then, end);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *four[] = { anvil_const_i32(ctx, 4) };
        anvil_build_call_checked(ctx, target, four, 1, "", NULL);
        anvil_build_br(ctx, end);
        anvil_set_insert_point(ctx, end);
        anvil_build_ret_void(ctx);
        CHECK(valid(func), "ranged threading builds verified IR");
        CHECK(anvil_pass_simplify_cfg(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "the CFG pass threads on the range");
        CHECK(over->last->true_block == then && count_op(func, ANVIL_OP_CMP_GT) == 2, "g's block reaches k's call without the test");
        CHECK(generate(module), "generate the ranged threading");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The chains and the threading under allocation failures. */
static void test_chain_allocation_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 2000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "chain.failures");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = make_func(ctx, module, "alpha", i32, params, 1);
        anvil_value_t *c = anvil_func_get_param(func, 0);
        anvil_block_t *letter = anvil_block_create(func, "letter");
        anvil_block_t *upper = anvil_block_create(func, "upper");
        anvil_block_t *join = anvil_block_create(func, "join");
        anvil_block_t *big = anvil_block_create(func, "big");
        anvil_block_t *none = anvil_block_create(func, "none");
        build_chained_range(ctx, func, c, 'a', 'z', letter, upper, "lower.high");
        anvil_set_insert_point(ctx, upper);
        build_chained_range(ctx, func, c, 'A', 'Z', letter, join, "upper.high");
        anvil_set_insert_point(ctx, letter);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, c, anvil_const_i32(ctx, 200), "over200"), big, none);
        anvil_set_insert_point(ctx, big);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, none);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        anvil_test_fail_alloc_after(ctx, allowance);
        bool ok = anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR &&
                  anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR;
        completed = ok;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        CHECK(valid(func), "the chain merges and the threading leave verified IR when an allocation fails");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "the chain merges and the threading complete once allocations succeed");
}

/* block: br (c >= lo), S, X with S testing c against hi on to T, every
 * arrangement of S's targets and of the OR form: `invert` puts T on S's
 * other edge (the compare inverted), `either` builds c < lo || c > hi
 * (X on the true edges).  X gets a PHI of `from_block` and `from_s`; S's
 * compare is also returned by T when `shared_compare`. */
static anvil_func_t *build_chain_shape(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, bool invert, bool either, int32_t from_block,
                                       int32_t from_s, bool shared_compare)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, name, i32, params, 1);
    anvil_value_t *c = anvil_func_get_param(func, 0);
    anvil_block_t *entry = anvil_func_get_entry(func);
    anvil_block_t *s = anvil_block_create(func, "s");
    anvil_block_t *x = anvil_block_create(func, "x");
    anvil_block_t *t = anvil_block_create(func, "t");
    if (either)
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, c, anvil_const_i32(ctx, 10), "low"), x, s);
    else
        anvil_build_br_cond(ctx, anvil_build_cmp_ge(ctx, c, anvil_const_i32(ctx, 10), "low"), s, x);
    anvil_set_insert_point(ctx, s);
    anvil_value_t *test = invert ? anvil_build_cmp_gt(ctx, c, anvil_const_i32(ctx, 20), "high") : anvil_build_cmp_le(ctx, c, anvil_const_i32(ctx, 20), "high");
    if (invert)
        anvil_build_br_cond(ctx, test, x, t);
    else
        anvil_build_br_cond(ctx, test, t, x);
    anvil_set_insert_point(ctx, x);
    anvil_value_t *outside = anvil_build_phi(ctx, i32, "outside");
    anvil_phi_add_incoming(outside, anvil_const_i32(ctx, from_block), entry);
    anvil_phi_add_incoming(outside, anvil_const_i32(ctx, from_s), s);
    anvil_build_ret(ctx, outside);
    anvil_set_insert_point(ctx, t);
    anvil_value_t *inside = anvil_build_phi(ctx, i32, "inside");
    anvil_phi_add_incoming(inside, anvil_const_i32(ctx, 3), s);
    anvil_build_ret(ctx, shared_compare ? anvil_build_add(ctx, inside, anvil_build_zext(ctx, test, i32, "test.int"), "inside.test") : inside);
    return func;
}

/* Chains with S's targets either way round, in the AND and the OR form,
 * merge into one compare; T's PHI then names the first block.  They stay
 * two branches when S's compare must be inverted but another block
 * reads it, or when X's PHIs take different values from the two tests. */
static void test_chain_shapes(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "chain.shapes");
        static const char *const names[2][2] = { { "both", "both.inverted" }, { "either", "either.inverted" } };
        for (int either = 0; either < 2; either++)
            for (int invert = 0; invert < 2; invert++) {
                anvil_func_t *func = build_chain_shape(ctx, module, names[either][invert], invert != 0, either != 0, 7, 7, false);
                CHECK(valid(func) && reduce_chains(func), "a chain shape reduces to a fixpoint");
                CHECK(count_op(func, ANVIL_OP_BR_COND) == 1, "a chain of two tests of one value is one branch, either way round");
            }
        anvil_func_t *shared = build_chain_shape(ctx, module, "shared", true, false, 7, 7, true);
        CHECK(valid(shared) && reduce_chains(shared), "a chain whose compare T reads reduces to a fixpoint");
        CHECK(count_op(shared, ANVIL_OP_BR_COND) == 2, "a compare another block reads is not inverted in place");
        anvil_func_t *apart = build_chain_shape(ctx, module, "apart", false, false, 7, 8, false);
        CHECK(valid(apart) && reduce_chains(apart), "a chain whose PHIs differ reduces to a fixpoint");
        CHECK(count_op(apart, ANVIL_OP_BR_COND) == 2, "tests whose failures X tells apart stay two branches");
        CHECK(generate(module), "generate the chain shapes");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* select(c, 1, zext d) is zext(c | d) and select(c, zext d, 0) zext(c & d):
 * C's c || d and c && d as values. */
static void test_boolean_selects(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "selects");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        for (int either = 0; either < 2; either++) {
            anvil_func_t *func = binary_func(ctx, module, either ? "either" : "both", i32);
            anvil_value_t *c = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "c");
            anvil_value_t *d = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, anvil_func_get_param(func, 1), anvil_const_i32(ctx, 9), "d"), i32, "d.int");
            anvil_value_t *chosen = either ? anvil_build_select(ctx, c, anvil_const_i32(ctx, 1), d, "chosen") : anvil_build_select(ctx, c, d, anvil_const_i32(ctx, 0), "chosen");
            anvil_build_ret(ctx, chosen);
            CHECK(anvil_pass_const_fold(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && valid(func),
                  "a boolean select folds");
            CHECK(count_op(func, ANVIL_OP_SELECT) == 0 && count_op(func, either ? ANVIL_OP_OR : ANVIL_OP_AND) == 1,
                  "c || d and c && d as values are one OR or AND, extended");
        }
        CHECK(generate(module), "generate the boolean selects");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 200; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "selects.failures");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_func_t *func = binary_func(ctx, module, "either", i32);
        anvil_value_t *c = anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "c");
        anvil_value_t *d = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, anvil_func_get_param(func, 1), anvil_const_i32(ctx, 9), "d"), i32, "d.int");
        anvil_build_ret(ctx, anvil_build_select(ctx, c, anvil_const_i32(ctx, 1), d, "chosen"));
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_pass_const_fold(func) != ANVIL_PASS_RUN_ERROR && count_op(func, ANVIL_OP_OR) == 1;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        CHECK(valid(func), "a boolean select fold leaves verified IR when an allocation fails");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "the boolean select fold completes once allocations succeed");
}

/* 'a' <= c && c <= 'z' of a loaded u8 c, and -5 <= s && s <= 5 of a
 * loaded i8 s, offset in the word (zext and sext of the load, which every
 * target loads extended), so the offset needs no wrap to 8 bits; with each
 * allocation failing in turn the pass leaves verified IR. */
static void build_narrow_load_ranges(anvil_ctx_t *ctx, anvil_func_t *func)
{
    anvil_value_t *c = anvil_build_load(ctx, anvil_type_u8(ctx), anvil_func_get_param(func, 0), "c");
    anvil_value_t *s = anvil_build_load(ctx, anvil_type_i8(ctx), anvil_func_get_param(func, 1), "s");
    anvil_value_t *letter = anvil_build_and(ctx, anvil_build_cmp_uge(ctx, c, anvil_const_u8(ctx, 'a'), "low"),
                                            anvil_build_cmp_ule(ctx, c, anvil_const_u8(ctx, 'z'), "high"), "letter");
    anvil_value_t *small = anvil_build_and(ctx, anvil_build_cmp_ge(ctx, s, anvil_const_i8(ctx, -5), "low"),
                                           anvil_build_cmp_le(ctx, s, anvil_const_i8(ctx, 5), "high"), "small");
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_xor(ctx, letter, small, "both"), anvil_type_u32(ctx), "result"));
}

static void test_narrow_load_ranges(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "loaded");
        anvil_type_t *params[] = { anvil_type_ptr(ctx, anvil_type_u8(ctx)), anvil_type_ptr(ctx, anvil_type_i8(ctx)) };
        anvil_func_t *func = make_func(ctx, module, "classes", anvil_type_u32(ctx), params, 2);
        build_narrow_load_ranges(ctx, func);
        CHECK(anvil_pass_strength_reduce(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && valid(func),
              "strength reduction reduces loaded range checks");
        unsigned word = (unsigned)anvil_ctx_get_arch_info(ctx)->word_size * 8;
        size_t subtracts = 0;
        for (const anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
            subtracts += instr->op == ANVIL_OP_SUB && anvil_type_bit_width(instr->result->type) == word;
        CHECK(count_op(func, ANVIL_OP_ZEXT) >= 1 && count_op(func, ANVIL_OP_SEXT) == 1 && subtracts == 2 && count_op(func, ANVIL_OP_CMP_ULE) == 2,
              "a loaded byte's range check is offset in the word, extended by its signedness");
        anvil_type_t *bytes[] = { params[0] };
        anvil_func_t *alpha = make_func(ctx, module, "alpha", anvil_type_u32(ctx), bytes, 1);
        anvil_value_t *c = anvil_build_load(ctx, anvil_type_u8(ctx), anvil_func_get_param(alpha, 0), "c");
        anvil_value_t *lower = anvil_build_and(ctx, anvil_build_cmp_uge(ctx, c, anvil_const_u8(ctx, 'a'), "low"),
                                               anvil_build_cmp_ule(ctx, c, anvil_const_u8(ctx, 'z'), "high"), "lower");
        anvil_value_t *upper = anvil_build_and(ctx, anvil_build_cmp_uge(ctx, c, anvil_const_u8(ctx, 'A'), "low"),
                                               anvil_build_cmp_ule(ctx, c, anvil_const_u8(ctx, 'Z'), "high"), "upper");
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_or(ctx, lower, upper, "letter"), anvil_type_u32(ctx), "result"));
        CHECK(anvil_pass_strength_reduce(alpha) == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(alpha) != ANVIL_PASS_RUN_ERROR && valid(alpha),
              "strength reduction reduces a loaded byte's letter test");
        CHECK(count_op(alpha, ANVIL_OP_CMP_ULE) == 1 && count_op(alpha, ANVIL_OP_AND) == 1,
              "the two ranges of one loaded byte, one bit apart, read one extension and merge in one run");
        CHECK(generate(module), "generate the loaded range checks");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 200; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "loaded.failures");
        anvil_type_t *params[] = { anvil_type_ptr(ctx, anvil_type_u8(ctx)), anvil_type_ptr(ctx, anvil_type_i8(ctx)) };
        anvil_func_t *func = make_func(ctx, module, "classes", anvil_type_u32(ctx), params, 2);
        build_narrow_load_ranges(ctx, func);
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR && count_op(func, ANVIL_OP_SEXT) == 1;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        CHECK(valid(func), "a loaded range check reduction leaves verified IR when an allocation fails");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "the loaded range check reduction completes once allocations succeed");
}

/* A byte the code reads extended (c = s[0], the u32 a hash reads) is
 * range-checked in that extension: no second extension to the word, whose
 * copy a two-operand target would pay for every byte. */
static void test_loaded_extension_reuse(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "reused");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = { anvil_type_ptr(ctx, anvil_type_u8(ctx)) };
        anvil_func_t *func = make_func(ctx, module, "digit", u32, params, 1);
        anvil_value_t *c = anvil_build_load(ctx, anvil_type_u8(ctx), anvil_func_get_param(func, 0), "c");
        anvil_value_t *wide = anvil_build_zext(ctx, c, u32, "wide");
        anvil_value_t *digit = anvil_build_and(ctx, anvil_build_cmp_uge(ctx, c, anvil_const_u8(ctx, '0'), "low"),
                                               anvil_build_cmp_ule(ctx, c, anvil_const_u8(ctx, '9'), "high"), "digit");
        anvil_value_t *hash = anvil_build_mul(ctx, wide, anvil_const_u32(ctx, 31), "hash");
        anvil_build_ret(ctx, anvil_build_add(ctx, hash, anvil_build_zext(ctx, digit, u32, "digit.int"), "result"));
        CHECK(anvil_pass_strength_reduce(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && valid(func),
              "strength reduction reduces the range check of a byte read extended");
        size_t offsets = 0;
        for (const anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
            offsets += instr->op == ANVIL_OP_SUB && instr->operands[0] == wide;
        CHECK(count_op(func, ANVIL_OP_ZEXT) == 2 && offsets == 1 && count_op(func, ANVIL_OP_CMP_ULE) == 1,
              "the range check offsets the byte's existing extension, adding none");
        CHECK(generate(module), "generate the reused extension");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The extension a range check reuses must have the check's signedness: a
 * signed byte read sign-extended (the i32 a hash reads) is offset in that
 * extension; read zero-extended, the signed check makes its own sign
 * extension (the zero extension's values above 127 are the byte's
 * negatives). */
static void test_loaded_extension_signedness(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++)
        for (int zero_extended = 0; zero_extended < 2; zero_extended++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_module_t *module = anvil_module_create(ctx, "signed.reuse");
            anvil_type_t *i32 = anvil_type_i32(ctx), *i8 = anvil_type_i8(ctx);
            anvil_type_t *params[] = { anvil_type_ptr(ctx, i8) };
            anvil_func_t *func = make_func(ctx, module, "digit", i32, params, 1);
            anvil_value_t *c = anvil_build_load(ctx, i8, anvil_func_get_param(func, 0), "c");
            anvil_value_t *wide = zero_extended ? anvil_build_zext(ctx, c, i32, "wide") : anvil_build_sext(ctx, c, i32, "wide");
            anvil_value_t *digit = anvil_build_and(ctx, anvil_build_cmp_ge(ctx, c, anvil_const_i8(ctx, '0'), "low"),
                                                   anvil_build_cmp_le(ctx, c, anvil_const_i8(ctx, '9'), "high"), "digit");
            anvil_value_t *hash = anvil_build_mul(ctx, wide, anvil_const_i32(ctx, 31), "hash");
            anvil_build_ret(ctx, anvil_build_add(ctx, hash, anvil_build_zext(ctx, digit, i32, "digit.int"), "result"));
            CHECK(anvil_pass_strength_reduce(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && valid(func),
                  "strength reduction reduces the signed range check of a byte read extended");
            const anvil_value_t *offset_of = NULL;
            for (const anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
                if (instr->op == ANVIL_OP_SUB && instr->operands[1]->kind == ANVIL_VAL_CONST_INT)
                    offset_of = instr->operands[0];
            bool signed_source = offset_of && offset_of->kind == ANVIL_VAL_INSTR && offset_of->data.instr->op == ANVIL_OP_SEXT &&
                                 offset_of->data.instr->operands[0] == c;
            CHECK(signed_source && (offset_of == wide) == !zero_extended && count_op(func, ANVIL_OP_SEXT) == 1 &&
                      count_op(func, ANVIL_OP_CMP_ULE) == 1,
                  zero_extended ? "a signed range check of a byte read zero-extended makes its own sign extension"
                                : "a signed range check offsets the byte's existing sign extension, adding none");
            CHECK(generate(module), "generate the signed extension reuse");
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* i counts 0 to 99 (i u< 100); a block guarded by x u< i computes
 * z = x + 1, whose facts follow from i's through the guard, which z does
 * not read: the sparse sweeps revisit only the readers of what changed, so
 * the full sweep confirming the fixpoint is what keeps z's facts sound
 * (z reaches 99; from i's first facts alone, i = 0, z cannot occur).  The facts of z alone
 * (anvil_opt_value_facts_for) are those of the full solve, and so are
 * those of the values the slice solves. */
static anvil_value_t *build_guarded_counter(anvil_ctx_t *ctx, anvil_module_t *module, anvil_func_t **made)
{
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = { u32, anvil_type_ptr(ctx, u32) };
    anvil_func_t *func = make_func(ctx, module, "guarded", anvil_type_void(ctx), params, 2);
    anvil_value_t *x = anvil_func_get_param(func, 0), *out = anvil_func_get_param(func, 1);
    anvil_block_t *entry = func->entry, *header = anvil_block_create(func, "header"), *test = anvil_block_create(func, "test");
    anvil_block_t *guarded = anvil_block_create(func, "guarded"), *latch = anvil_block_create(func, "latch"), *exit = anvil_block_create(func, "exit");
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, anvil_const_u32(ctx, 100), "more"), test, exit);
    anvil_set_insert_point(ctx, test);
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, x, i, "below"), guarded, latch);
    anvil_set_insert_point(ctx, guarded);
    anvil_value_t *z = anvil_build_add(ctx, x, anvil_const_u32(ctx, 1), "z");
    anvil_build_store(ctx, z, out);
    anvil_build_br(ctx, latch);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), entry);
    anvil_phi_add_incoming(i, next, latch);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    *made = func;
    return z;
}

static bool same_int_facts(anvil_int_facts_t left, anvil_int_facts_t right)
{
    return left.zero == right.zero && left.one == right.one && left.umin == right.umin && left.umax == right.umax && left.smin == right.smin &&
           left.smax == right.smax;
}

static void test_slice_and_confirming_sweep(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "slice");
    anvil_func_t *func = NULL;
    anvil_value_t *z = build_guarded_counter(ctx, module, &func);
    CHECK(valid(func), "the guarded counter verifies");
    anvil_def_use_t uses;
    anvil_opt_cfg_t cfg;
    bool built = anvil_def_use_build(func, &uses);
    bool cfg_built = built && anvil_opt_cfg_build(func, &cfg);
    anvil_value_facts_t *full = cfg_built ? anvil_opt_value_facts(func, &uses, &cfg) : NULL;
    const anvil_value_t *queries[] = { z };
    anvil_value_facts_t *slice = cfg_built ? anvil_opt_value_facts_for(func, &uses, &cfg, queries, 1) : NULL;
    CHECK(full && slice, "the full and the sliced solves complete");
    if (full && slice) {
        anvil_int_facts_t whole = anvil_opt_facts_of(full, z), part = anvil_opt_facts_of(slice, z);
        if (!(whole.umin <= whole.umax && whole.umin <= 1 && whole.umax >= 99))
            fprintf(stderr, "z: umin %llu umax %llu smin %lld smax %lld zero %llx one %llx\n", (unsigned long long)whole.umin, (unsigned long long)whole.umax,
                    (long long)whole.smin, (long long)whole.smax, (unsigned long long)whole.zero, (unsigned long long)whole.one);
        CHECK(whole.umin <= whole.umax && whole.umin <= 1 && whole.umax >= 99,
              "the confirming sweep gives a value facts its guard's final ones allow (z = x + 1 reaches 99 under x u< i, i u< 100)");
        CHECK(same_int_facts(whole, part), "the facts of a query alone equal the full solve's");
        size_t solved_equal = 0, compared = 0;
        for (size_t index = 0; index < uses.count; index++) {
            const anvil_instr_t *instr = uses.instructions[index];
            if (!instr->result || !anvil_type_is_integer(instr->result->type))
                continue;
            anvil_int_facts_t sliced = anvil_opt_facts_of(slice, instr->result);
            bool unknown = sliced.umin == 0 && sliced.zero == 0 && sliced.one == 0 && sliced.umax == anvil_opt_width_mask(anvil_type_bit_width(instr->result->type));
            if (unknown && !same_int_facts(sliced, anvil_opt_facts_of(full, instr->result)))
                continue;
            compared++;
            solved_equal += same_int_facts(sliced, anvil_opt_facts_of(full, instr->result));
        }
        CHECK(compared >= 4 && solved_equal == compared, "every value the slice solves has the full solve's facts");
    }
    anvil_opt_value_facts_destroy(full);
    anvil_opt_value_facts_destroy(slice);
    if (cfg_built)
        anvil_opt_cfg_destroy(&cfg);
    if (built)
        anvil_def_use_destroy(&uses);
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 400; allowance++) {
        anvil_test_fail_alloc_after(ctx, allowance);
        built = anvil_def_use_build(func, &uses);
        cfg_built = built && anvil_opt_cfg_build(func, &cfg);
        slice = cfg_built ? anvil_opt_value_facts_for(func, &uses, &cfg, queries, 1) : NULL;
        completed = slice != NULL;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        anvil_opt_value_facts_destroy(slice);
        if (cfg_built)
            anvil_opt_cfg_destroy(&cfg);
        if (built)
            anvil_def_use_destroy(&uses);
    }
    CHECK(completed, "the sliced solve completes once allocations succeed");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* x - (x & 7) is x & -8, with the mask on either side; y - (x & 7) stays. */
static void test_masked_difference(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "masked");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32, i32 };
        anvil_func_t *func = make_func(ctx, module, "whole_steps", i32, params, 2);
        anvil_value_t *x = anvil_func_get_param(func, 0), *y = anvil_func_get_param(func, 1);
        anvil_value_t *seven = anvil_const_i32(ctx, 7);
        anvil_value_t *right = anvil_build_sub(ctx, x, anvil_build_and(ctx, x, seven, "rest"), "end");
        anvil_value_t *left = anvil_build_sub(ctx, x, anvil_build_and(ctx, seven, x, "rest.left"), "end.left");
        anvil_value_t *other = anvil_build_sub(ctx, y, anvil_build_and(ctx, x, seven, "rest.other"), "other");
        anvil_build_ret(ctx, anvil_build_xor(ctx, anvil_build_xor(ctx, right, left, "both"), other, "result"));
        CHECK(anvil_pass_const_fold(func) == ANVIL_PASS_RUN_CHANGED && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && valid(func),
              "constant folding rewrites x - (x & c)");
        size_t whole = 0;
        for (const anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
            whole += instr->op == ANVIL_OP_AND && instr->operands[0] == x && instr->operands[1]->kind == ANVIL_VAL_CONST_INT &&
                     instr->operands[1]->data.i == -8;
        CHECK(whole == 2 && count_op(func, ANVIL_OP_SUB) == 1 && count_op(func, ANVIL_OP_AND) == 3,
              "x - (x & 7) is x & -8 whichever side the mask is on, and y - (x & 7) stays");
        CHECK(generate(module), "generate the masked differences");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* ORs of range checks (x - lo) u<= span that do not merge into one: spans
 * that differ, a range crossing bit k, starts two bits apart. */
static void test_unmerged_ranges(void)
{
    static const struct {
        const char *name;
        uint32_t low[2], span[2];
    } shapes[] = {
        { "spans", { 'a', 'A' }, { 25, 24 } },
        { "crossing", { 24, 56 }, { 16, 16 } },
        { "two.bits", { 1, 49 }, { 3, 3 } },
    };
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "unmerged");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        for (size_t s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++) {
            anvil_func_t *func = binary_func(ctx, module, shapes[s].name, u32);
            anvil_value_t *x = anvil_func_get_param(func, 0);
            anvil_value_t *tests[2];
            for (size_t k = 0; k < 2; k++)
                tests[k] = anvil_build_cmp_ule(ctx, anvil_build_sub(ctx, x, anvil_const_u32(ctx, shapes[s].low[k]), "offset"),
                                               anvil_const_u32(ctx, shapes[s].span[k]), "inside");
            anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_or(ctx, tests[0], tests[1], "either"), u32, "result"));
            CHECK(anvil_pass_strength_reduce(func) != ANVIL_PASS_RUN_ERROR && valid(func), "strength reduction runs on two range checks");
            CHECK(count_op(func, ANVIL_OP_AND) == 0 && count_op(func, ANVIL_OP_CMP_ULE) == 2, "range checks not one bit apart stay two");
        }
        CHECK(generate(module), "generate the unmerged ranges");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Whether terminator `term` names `block` as a target. */
static bool names_block(const anvil_instr_t *term, const anvil_block_t *block)
{
    if (!term)
        return false;
    bool named = term->true_block == block || (term->op == ANVIL_OP_BR_COND && term->false_block == block);
    for (size_t k = 0; term->op == ANVIL_OP_SWITCH && k < term->num_switch_cases; k++)
        named |= term->switch_blocks[k] == block;
    return named;
}

/* Whether every cycle of `func`'s CFG has one entry: with the edges to a
 * dominator (back edges) left out, the CFG has no cycle. */
static bool reducible(anvil_func_t *func)
{
    anvil_opt_cfg_t cfg;
    if (!anvil_opt_cfg_build(func, &cfg))
        return false;
    unsigned char *state = calloc(cfg.count ? cfg.count : 1, 1);
    size_t *stack = calloc(cfg.count ? cfg.count : 1, sizeof(*stack)), *next = calloc(cfg.count ? cfg.count : 1, sizeof(*next));
    bool acyclic = state && stack && next;
    for (size_t root = 0; acyclic && root < cfg.count; root++) {
        if (state[root])
            continue;
        size_t depth = 0;
        stack[depth++] = root;
        state[root] = 1;
        next[root] = cfg.successor_offsets[root];
        while (depth && acyclic) {
            size_t block = stack[depth - 1];
            if (next[block] == cfg.successor_offsets[block + 1]) {
                state[block] = 2;
                depth--;
                continue;
            }
            size_t successor = cfg.successors[next[block]++];
            if (anvil_opt_cfg_dominates(&cfg, successor, block))
                continue;
            if (state[successor] == 1)
                acyclic = false;
            else if (!state[successor]) {
                state[successor] = 1;
                next[successor] = cfg.successor_offsets[successor];
                stack[depth++] = successor;
            }
        }
    }
    free(state);
    free(stack);
    free(next);
    anvil_opt_cfg_destroy(&cfg);
    return acyclic;
}

/* A loop whose header has no PHIs and tests x > 5, entered from `large`
 * (where x > 10 holds) and, when `other_entry`, from `small` too.  The
 * edges from `large` and from the body decide the header's test: threading
 * `large`'s into the body while `small` still enters at the header would
 * give the loop two entries, so the CFG pass leaves every loop one entry
 * (keeps_single_entry), threading each edge in turn.  Returns how many
 * compares x > 5 remain. */
static size_t loop_entry_threading(anvil_arch_t arch, bool other_entry, bool *reduced)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "loop.entries");
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_func_t *callee = anvil_func_declare(module, "effect", anvil_type_func(ctx, void_type, &i32, 1, false));
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, "entries", void_type, params, 1);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_block_t *large = anvil_block_create(func, "large"), *small = other_entry ? anvil_block_create(func, "small") : NULL;
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 10), "large"), large, other_entry ? small : exit);
    anvil_value_t *argument[] = { x };
    anvil_set_insert_point(ctx, large);
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument, 1, "", NULL);
    anvil_build_br(ctx, header);
    if (small) {
        anvil_set_insert_point(ctx, small);
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument, 1, "", NULL);
        anvil_build_br(ctx, header);
    }
    anvil_set_insert_point(ctx, header);
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 5), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument, 1, "", NULL);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    *reduced = valid(func) && anvil_pass_simplify_cfg(func) == ANVIL_PASS_RUN_CHANGED && valid(func) && reducible(func);
    size_t compares = count_op(func, ANVIL_OP_CMP_GT);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return compares;
}

/* A loop whose header merges q (x from `large`, where x > 10 holds, and
 * from `small`, where it does not, and the body's call result) and tests
 * q > 5: only `large`'s edge decides it, and q is read nowhere past the
 * header, so threading that edge into the body needs no PHI repaired; it
 * would give the loop a second entry while `small` (with `other_entry`)
 * still enters at the header, so the edge stays (keeps_single_entry).
 * Without `small`, the body becomes the loop's one entry. */
static anvil_func_t *build_loop_entries_phi(anvil_ctx_t *ctx, anvil_module_t *module, bool other_entry, anvil_block_t **large_block, anvil_block_t **body_block)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_func_t *callee = anvil_func_declare(module, "next", anvil_type_func(ctx, i32, &i32, 1, false));
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, "entries", void_type, params, 1);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_block_t *large = anvil_block_create(func, "large"), *small = other_entry ? anvil_block_create(func, "small") : NULL;
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 10), "large"), large, other_entry ? small : exit);
    anvil_value_t *argument[] = { x };
    anvil_set_insert_point(ctx, large);
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument, 1, "", NULL);
    anvil_build_br(ctx, header);
    if (small) {
        anvil_set_insert_point(ctx, small);
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument, 1, "", NULL);
        anvil_build_br(ctx, header);
    }
    anvil_set_insert_point(ctx, header);
    anvil_value_t *q = anvil_build_phi(ctx, i32, "q");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, q, anvil_const_i32(ctx, 5), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *again = NULL;
    anvil_build_call_checked(ctx, anvil_func_get_value(callee), argument, 1, "again", &again);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(q, x, large);
    if (small)
        anvil_phi_add_incoming(q, x, small);
    anvil_phi_add_incoming(q, again, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    *large_block = large;
    *body_block = body;
    return func;
}

/* Whether the CFG pass sends `large` straight to the body of that loop. */
static bool loop_entry_threading_phi(anvil_arch_t arch, bool other_entry, bool *reduced)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "loop.entries.phi");
    anvil_block_t *large, *body;
    anvil_func_t *func = build_loop_entries_phi(ctx, module, other_entry, &large, &body);
    *reduced = valid(func) && anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR && valid(func) && reducible(func);
    const anvil_instr_t *term = large->last;
    bool entered = term && term->op == ANVIL_OP_BR && term->num_operands == 0 && names_block(term, body);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return entered;
}

/* The loop entry threading under failing allocations: verified IR at
 * every count, and the threading once allocations succeed. */
static void test_loop_entry_allocation_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 2000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "loop.entries.failures");
        anvil_block_t *large, *body;
        anvil_func_t *func = build_loop_entries_phi(ctx, module, false, &large, &body);
        anvil_test_fail_alloc_after(ctx, allowance);
        bool ran = anvil_pass_simplify_cfg(func) != ANVIL_PASS_RUN_ERROR;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        completed = ran && names_block(large->last, body);
        CHECK(valid(func), "the loop entry threading leaves verified IR when an allocation fails");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "the loop entry threading completes once allocations succeed");
}

/* The threading reads a join PHI as its value on each edge: p = 11 from
 * g's block decides p > 5 there, p = x from h's does not (that edge keeps
 * the test).  A loop header is not threaded from its entry edge (the
 * loop would turn into another).  A switch whose case 3 enters a
 * test of v > 10 goes past it. */
static void test_ranged_threading_shapes(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "threading.shapes");
        anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
        anvil_func_t *callee = anvil_func_declare(module, "effect", anvil_type_func(ctx, void_type, &i32, 1, false));
        anvil_value_t *target = anvil_func_get_value(callee);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = make_func(ctx, module, "phi", void_type, params, 1);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_block_t *entry = anvil_func_get_entry(func);
        anvil_block_t *over = anvil_block_create(func, "over");
        anvil_block_t *join = anvil_block_create(func, "join");
        anvil_block_t *then = anvil_block_create(func, "then");
        anvil_block_t *end = anvil_block_create(func, "end");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 0), "positive"), over, join);
        anvil_set_insert_point(ctx, over);
        anvil_value_t *one[] = { anvil_const_i32(ctx, 1) };
        anvil_build_call_checked(ctx, target, one, 1, "", NULL);
        anvil_build_br(ctx, join);
        anvil_set_insert_point(ctx, join);
        anvil_value_t *p = anvil_build_phi(ctx, i32, "p");
        anvil_phi_add_incoming(p, anvil_const_i32(ctx, 11), over);
        anvil_phi_add_incoming(p, x, entry);
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, p, anvil_const_i32(ctx, 5), "over5"), then, end);
        anvil_set_insert_point(ctx, then);
        anvil_value_t *args[] = { p };
        anvil_build_call_checked(ctx, target, args, 1, "", NULL);
        anvil_build_br(ctx, end);
        anvil_set_insert_point(ctx, end);
        anvil_build_ret_void(ctx);
        CHECK(valid(func), "a join PHI's threading builds verified IR");
        CHECK(anvil_pass_simplify_cfg(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "the CFG pass threads on a join PHI");
        CHECK(over->last->true_block != join && count_op(func, ANVIL_OP_CMP_GT) == 2, "g's block skips p > 5, the entry edge keeps it");

        anvil_func_t *loop = make_func(ctx, module, "loop", void_type, params, 1);
        anvil_value_t *first = anvil_func_get_param(loop, 0);
        anvil_block_t *pre = anvil_block_create(loop, "pre");
        anvil_block_t *header = anvil_block_create(loop, "header");
        anvil_block_t *body = anvil_block_create(loop, "body");
        anvil_block_t *exit = anvil_block_create(loop, "exit");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, first, anvil_const_i32(ctx, 10), "large"), pre, exit);
        anvil_set_insert_point(ctx, pre);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, i, anvil_const_i32(ctx, 5), "more"), body, exit);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *iteration[] = { i };
        anvil_build_call_checked(ctx, target, iteration, 1, "", NULL);
        anvil_value_t *next = anvil_build_sub(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, first, pre);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, exit);
        anvil_build_ret_void(ctx);
        CHECK(valid(loop) && anvil_pass_simplify_cfg(loop) != ANVIL_PASS_RUN_ERROR && valid(loop), "the CFG pass runs on a counted loop");
        bool entered_past_header = false;
        for (const anvil_block_t *block = loop->blocks; block; block = block->next)
            entered_past_header |= block != header && block->last && (block->last->true_block == body || block->last->false_block == body);
        CHECK(count_op(loop, ANVIL_OP_CMP_GT) == 2 && !entered_past_header,
              "a loop entry the facts decide (x > 10, then i = x > 5) still enters at the header, its PHI needing a repair");

        anvil_func_t *cases = make_func(ctx, module, "cases", void_type, params, 1);
        anvil_value_t *v = anvil_func_get_param(cases, 0);
        anvil_block_t *dispatch = anvil_func_get_entry(cases);
        anvil_block_t *other = anvil_block_create(cases, "other");
        anvil_block_t *test = anvil_block_create(cases, "test");
        anvil_block_t *large = anvil_block_create(cases, "large");
        anvil_block_t *done = anvil_block_create(cases, "done");
        anvil_instr_t *chooser = anvil_build_switch(ctx, v, other);
        anvil_switch_add_case(chooser, anvil_const_i32(ctx, 3), test);
        anvil_switch_add_case(chooser, anvil_const_i32(ctx, 40), other);
        anvil_set_insert_point(ctx, other);
        anvil_value_t *zero[] = { anvil_const_i32(ctx, 0) };
        anvil_build_call_checked(ctx, target, zero, 1, "", NULL);
        anvil_build_br(ctx, test);
        anvil_set_insert_point(ctx, test);
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, v, anvil_const_i32(ctx, 10), "over10"), large, done);
        anvil_set_insert_point(ctx, large);
        anvil_value_t *value[] = { v };
        anvil_build_call_checked(ctx, target, value, 1, "", NULL);
        anvil_build_br(ctx, done);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret_void(ctx);
        CHECK(valid(cases) && anvil_pass_simplify_cfg(cases) == ANVIL_PASS_RUN_CHANGED && valid(cases), "the CFG pass threads a switch's cases");
        CHECK(names_block(dispatch->last, done) && !names_block(dispatch->last, test) && count_op(cases, ANVIL_OP_CMP_GT) == 1,
              "case 3 goes past v > 10 to its outcome, the other cases' path keeps the test");
        CHECK(generate(module), "generate the threading shapes");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A function of `count` tests of one value in sequence, each if/else
 * joining before the next: every join is a threading candidate. */
static anvil_func_t *build_test_sequence(anvil_ctx_t *ctx, anvil_module_t *module, size_t count)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_func_t *callee = anvil_func_declare(module, "mark", anvil_type_func(ctx, void_type, &i32, 1, false));
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, "sequence", void_type, params, 1);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    for (size_t k = 0; k < count; k++) {
        anvil_block_t *yes = anvil_block_create(func, "yes");
        anvil_block_t *no = anvil_block_create(func, "no");
        anvil_block_t *next = anvil_block_create(func, "next");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, (int32_t)k), "test"), yes, no);
        for (int side = 0; side < 2; side++) {
            anvil_set_insert_point(ctx, side ? no : yes);
            anvil_value_t *args[] = { anvil_const_i32(ctx, side ? -(int32_t)k : (int32_t)k) };
            anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, "", NULL);
            anvil_build_br(ctx, next);
        }
        anvil_set_insert_point(ctx, next);
    }
    anvil_build_ret_void(ctx);
    return func;
}

/* 300 tests of one value in sequence: on each "no" edge the next test is
 * decided, so the pipeline threads about 300 edges.  The threading
 * threads every edge one solve of the facts decides, so it converges
 * within the pipeline's rounds. */
static void test_long_test_sequence(void)
{
    enum { TESTS = 300 };
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "sequence");
    anvil_func_t *func = build_test_sequence(ctx, module, TESTS);
    CHECK(valid(func) && anvil_module_optimize(module) == ANVIL_OK && valid(func), "the pipeline converges on 300 tests in sequence");
    size_t joined_tests = 0;
    for (const anvil_block_t *test = func->blocks; test; test = test->next) {
        size_t entries = 0;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            entries += block->last && (block->last->true_block == test || block->last->false_block == test);
        joined_tests += test->last && test->last->op == ANVIL_OP_BR_COND && entries > 1;
    }
    CHECK(joined_tests == 0, "each test is entered from the block before it only: the decided edges go past it");
    CHECK(generate(module), "generate the tests in sequence");
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* The value returned as zext(all of `tests`): known_bits folds the
 * compares that hold, so the function returns 1 when every one does. */
static void return_all(anvil_ctx_t *ctx, anvil_value_t **tests, size_t count)
{
    anvil_value_t *all = tests[0];
    for (size_t index = 1; index < count; index++)
        all = anvil_build_and(ctx, all, tests[index], "all");
    anvil_build_ret(ctx, anvil_build_zext(ctx, all, anvil_type_i32(ctx), "all.int"));
}

/* The value of the function's return after known_bits and dce, outside
 * the blocks its guards leave by: 1 when every compare folded true, -1
 * when it is not a constant. */
static int64_t folded_result(anvil_func_t *func)
{
    if (anvil_pass_known_bits(func) == ANVIL_PASS_RUN_ERROR || !valid(func))
        return -1;
    anvil_pass_dce(func);
    for (const anvil_block_t *block = func->blocks; block; block = block->next)
        if (block->last && block->last->op == ANVIL_OP_RET && block->last->num_operands == 1 && (!block->name || strncmp(block->name, "outside", 7) != 0)) {
            const anvil_value_t *value = block->last->operands[0];
            return value->kind == ANVIL_VAL_CONST_INT ? value->data.i : -1;
        }
    return -1;
}

/* Enters a block where `condition` holds and leaves the builder there;
 * the other edge returns 0. */
static void guard(anvil_ctx_t *ctx, anvil_func_t *func, anvil_value_t *condition)
{
    anvil_block_t *inside = anvil_block_create(func, "inside");
    anvil_block_t *outside = anvil_block_create(func, "outside");
    anvil_build_br_cond(ctx, condition, inside, outside);
    anvil_set_insert_point(ctx, outside);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
    anvil_set_insert_point(ctx, inside);
}

/* Arithmetic at the ends of ranges, folded where the facts hold and kept
 * where a value wraps:
 *   x in [0, 10] (i32): x - 5 in [-5, 5], so x - 5 < 6 and x - 5 > -6;
 *   u in [0, 10] (u32): u - 5 wraps, so (u - 5) u< 6 stays;
 *   x in [10, 20] over d in [-2, 3]: |x / d| <= 20, x % d in [0, 2];
 *   m in [MIN, MIN + 1]: 0 - m wraps to MIN, so 0 - m > 0 stays;
 *   (u & 0xff) << (u & 3) u< 0x800 and u >> (d | 1) u< 0x80000000 (d a
 *   shift count of at least 1);
 *   a trunc to i8 of y in [0, 100] (i64) is non-negative, of z in [0, 300]
 *   it is not;
 *   x + 10 with no-wrap, x >= 0, is at least 10. */
static void test_range_ends(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "ends");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *i64 = anvil_type_i64(ctx), *i8 = anvil_type_i8(ctx);
        anvil_type_t *params[] = { i32, u32, i32, i64 };

        anvil_func_t *sums = make_func(ctx, module, "sums", i32, params, 4);
        anvil_value_t *x = anvil_func_get_param(sums, 0);
        anvil_value_t *u = anvil_func_get_param(sums, 1);
        guard(ctx, sums, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 0), "x.low"),
                                         anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, 10), "x.high"), "x.in"));
        guard(ctx, sums, anvil_build_cmp_ule(ctx, u, anvil_const_u32(ctx, 10), "u.in"));
        anvil_value_t *shifted = anvil_build_sub(ctx, x, anvil_const_i32(ctx, 5), "shifted");
        anvil_value_t *wrapped = anvil_build_sub(ctx, u, anvil_const_u32(ctx, 5), "wrapped");
        anvil_value_t *sum_tests[] = { anvil_build_cmp_lt(ctx, shifted, anvil_const_i32(ctx, 6), "below6"),
                                       anvil_build_cmp_gt(ctx, shifted, anvil_const_i32(ctx, -6), "above.m6"),
                                       anvil_build_cmp_ult(ctx, wrapped, anvil_const_u32(ctx, 6), "wraps") };
        return_all(ctx, sum_tests, 3);
        CHECK(folded_result(sums) == -1 && count_op(sums, ANVIL_OP_CMP_LT) == 0 && count_op(sums, ANVIL_OP_CMP_GT) == 0 &&
              count_op(sums, ANVIL_OP_CMP_ULT) == 1,
              "x - 5 of x in [0, 10] lies in [-5, 5]; the unsigned u - 5 wraps and keeps its compare");

        anvil_func_t *divisions = make_func(ctx, module, "divisions", i32, params, 4);
        x = anvil_func_get_param(divisions, 0);
        anvil_value_t *d = anvil_func_get_param(divisions, 2);
        guard(ctx, divisions, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 10), "x.low"),
                                              anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, 20), "x.high"), "x.in"));
        guard(ctx, divisions, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, d, anvil_const_i32(ctx, -2), "d.low"),
                                              anvil_build_cmp_le(ctx, d, anvil_const_i32(ctx, 3), "d.high"), "d.in"));
        anvil_value_t *quotient = anvil_build_sdiv(ctx, x, d, "quotient");
        anvil_value_t *remainder = anvil_build_smod(ctx, x, d, "remainder");
        anvil_value_t *division_tests[] = { anvil_build_cmp_le(ctx, quotient, anvil_const_i32(ctx, 20), "q.high"),
                                            anvil_build_cmp_ge(ctx, quotient, anvil_const_i32(ctx, -20), "q.low"),
                                            anvil_build_cmp_lt(ctx, remainder, anvil_const_i32(ctx, 3), "r.high"),
                                            anvil_build_cmp_ge(ctx, remainder, anvil_const_i32(ctx, 0), "r.low") };
        return_all(ctx, division_tests, 4);
        CHECK(folded_result(divisions) == 1, "quotients and remainders over a divisor crossing zero keep the dividend's magnitude and sign");

        anvil_func_t *negation = make_func(ctx, module, "negation", i32, params, 4);
        x = anvil_func_get_param(negation, 0);
        guard(ctx, negation, anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, INT32_MIN + 1), "x.min"));
        anvil_value_t *negated = anvil_build_neg(ctx, x, "negated");
        anvil_value_t *negation_tests[] = { anvil_build_cmp_gt(ctx, negated, anvil_const_i32(ctx, 0), "positive") };
        return_all(ctx, negation_tests, 1);
        CHECK(folded_result(negation) == -1 && count_op(negation, ANVIL_OP_CMP_GT) == 1, "the negation of MIN wraps to MIN");

        anvil_func_t *shifts = make_func(ctx, module, "shifts", i32, params, 4);
        u = anvil_func_get_param(shifts, 1);
        anvil_value_t *count = anvil_build_or(ctx, anvil_build_and(ctx, u, anvil_const_u32(ctx, 7), "low3"), anvil_const_u32(ctx, 1), "count");
        anvil_value_t *left = anvil_build_shl(ctx, anvil_build_and(ctx, u, anvil_const_u32(ctx, 0xff), "byte"),
                                              anvil_build_and(ctx, u, anvil_const_u32(ctx, 3), "low2"), "left");
        anvil_value_t *right = anvil_build_shr(ctx, u, count, "right");
        anvil_value_t *shift_tests[] = { anvil_build_cmp_ult(ctx, left, anvil_const_u32(ctx, 0x800), "left.high"),
                                         anvil_build_cmp_ult(ctx, right, anvil_const_u32(ctx, 0x80000000u), "right.high") };
        return_all(ctx, shift_tests, 2);
        CHECK(folded_result(shifts) == 1, "shifts by bounded variable counts keep the bounds of their extreme counts");

        anvil_func_t *narrowing = make_func(ctx, module, "narrowing", i32, params, 4);
        anvil_value_t *y = anvil_func_get_param(narrowing, 3);
        anvil_block_t *small = anvil_block_create(narrowing, "small");
        anvil_block_t *large = anvil_block_create(narrowing, "large");
        anvil_build_br_cond(ctx, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, y, anvil_const_i64(ctx, 0), "y.low"),
                                                 anvil_build_cmp_le(ctx, y, anvil_const_i64(ctx, 100), "y.high"), "y.in"), small, large);
        anvil_set_insert_point(ctx, small);
        anvil_value_t *small_byte = anvil_build_trunc(ctx, y, i8, "small.byte");
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_ge(ctx, small_byte, anvil_const_i8(ctx, 0), "small.sign"), i32, "small.int"));
        anvil_set_insert_point(ctx, large);
        guard(ctx, narrowing, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, y, anvil_const_i64(ctx, 0), "z.low"),
                                              anvil_build_cmp_le(ctx, y, anvil_const_i64(ctx, 300), "z.high"), "z.in"));
        anvil_value_t *large_byte = anvil_build_trunc(ctx, y, i8, "large.byte");
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_ge(ctx, large_byte, anvil_const_i8(ctx, 0), "large.sign"), i32, "large.int"));
        CHECK(anvil_pass_known_bits(narrowing) == ANVIL_PASS_RUN_CHANGED && valid(narrowing) && count_op(narrowing, ANVIL_OP_CMP_GE) == 3,
              "a truncation that keeps the value keeps its sign; one that drops bits does not");

        anvil_func_t *flagged = make_func(ctx, module, "flagged", i32, params, 4);
        x = anvil_func_get_param(flagged, 0);
        guard(ctx, flagged, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 0), "x.low"));
        anvil_value_t *plus = anvil_build_add(ctx, x, anvil_const_i32(ctx, 10), "plus");
        anvil_set_no_wrap(plus, true);
        anvil_value_t *flagged_tests[] = { anvil_build_cmp_ge(ctx, plus, anvil_const_i32(ctx, 10), "at.least10") };
        return_all(ctx, flagged_tests, 1);
        CHECK(folded_result(flagged) == 1, "a no-wrap sum of x >= 0 and 10 is at least 10");

        CHECK(generate(module), "generate the range ends");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Loops and joins:
 *   i = phi(1, i * 3) keeps its low bit (odd times odd) once its bounds
 *   give up, and i u< 1000 stays;
 *   an irreducible pair of blocks swapping 3 and 5 keeps both in [3, 5];
 *   a loop header entered once from a guarded edge (n < 50) and again
 *   from its latch keeps the guard in the loop (n < 100). */
static void test_loop_shapes(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "loops");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = { u32, i32 };

        anvil_func_t *odd = make_func(ctx, module, "odd", i32, params, 2);
        anvil_value_t *limit = anvil_func_get_param(odd, 0);
        anvil_block_t *header = anvil_block_create(odd, "header");
        anvil_block_t *body = anvil_block_create(odd, "body");
        anvil_block_t *done = anvil_block_create(odd, "done");
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, u32, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, limit, "more"), body, done);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *next = anvil_build_mul(ctx, i, anvil_const_u32(ctx, 3), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_u32(ctx, 1), odd->entry);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, done);
        anvil_value_t *odd_tests[] = { anvil_build_cmp_eq(ctx, anvil_build_and(ctx, i, anvil_const_u32(ctx, 1), "low"), anvil_const_u32(ctx, 1), "is.odd"),
                                       anvil_build_cmp_ult(ctx, i, anvil_const_u32(ctx, 1000), "small") };
        return_all(ctx, odd_tests, 2);
        CHECK(folded_result(odd) == -1 && count_op(odd, ANVIL_OP_CMP_EQ) == 0 && count_op(odd, ANVIL_OP_CMP_ULT) == 2,
              "a PHI whose bounds give up keeps the bits every round agrees on");

        anvil_func_t *irreducible = make_func(ctx, module, "irreducible", i32, params, 2);
        anvil_value_t *n = anvil_func_get_param(irreducible, 1);
        anvil_block_t *first = anvil_block_create(irreducible, "first");
        anvil_block_t *second = anvil_block_create(irreducible, "second");
        anvil_block_t *out = anvil_block_create(irreducible, "out");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "start"), first, second);
        anvil_set_insert_point(ctx, first);
        anvil_value_t *p = anvil_build_phi(ctx, i32, "p");
        anvil_value_t *p_low = anvil_build_cmp_ge(ctx, p, anvil_const_i32(ctx, 3), "p.low");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, -7), "stop.first"), out, second);
        anvil_set_insert_point(ctx, second);
        anvil_value_t *q = anvil_build_phi(ctx, i32, "q");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_i32(ctx, 7), "stop.second"), out, first);
        anvil_phi_add_incoming(p, anvil_const_i32(ctx, 3), irreducible->entry);
        anvil_phi_add_incoming(p, q, second);
        anvil_phi_add_incoming(q, anvil_const_i32(ctx, 5), irreducible->entry);
        anvil_phi_add_incoming(q, p, first);
        anvil_set_insert_point(ctx, out);
        anvil_value_t *r = anvil_build_phi(ctx, i32, "r");
        anvil_value_t *seen = anvil_build_phi(ctx, anvil_type_i1(ctx), "seen");
        anvil_phi_add_incoming(r, p, first);
        anvil_phi_add_incoming(r, q, second);
        anvil_phi_add_incoming(seen, p_low, first);
        anvil_phi_add_incoming(seen, anvil_const_i1(ctx, true), second);
        anvil_value_t *irreducible_tests[] = { seen, anvil_build_cmp_le(ctx, r, anvil_const_i32(ctx, 5), "r.high") };
        return_all(ctx, irreducible_tests, 2);
        CHECK(valid(irreducible) && folded_result(irreducible) == 1, "an irreducible cycle of PHIs settles on the values it moves");

        anvil_func_t *guarded = make_func(ctx, module, "guarded", i32, params, 2);
        n = anvil_func_get_param(guarded, 1);
        anvil_block_t *loop = anvil_block_create(guarded, "loop");
        anvil_block_t *leave = anvil_block_create(guarded, "leave");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 50), "small"), loop, leave);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *k = anvil_build_phi(ctx, i32, "k");
        anvil_value_t *inside = anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 100), "inside");
        anvil_value_t *step = anvil_build_add(ctx, k, anvil_build_zext(ctx, inside, i32, "inside.int"), "step");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, step, n, "again"), loop, leave);
        anvil_phi_add_incoming(k, anvil_const_i32(ctx, 0), guarded->entry);
        anvil_phi_add_incoming(k, step, loop);
        anvil_set_insert_point(ctx, leave);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        CHECK(anvil_pass_known_bits(guarded) == ANVIL_PASS_RUN_CHANGED && valid(guarded) && count_op(guarded, ANVIL_OP_CMP_LT) == 2,
              "a loop header's guard comes from its only edge from outside the loop");

        CHECK(generate(module), "generate the loop shapes");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Conditions:
 *   two cases of a switch into one block fix nothing there;
 *   x != 0 and x != 255 of a u8 exclude its range ends, x != 5 nothing;
 *   !(x < 10 || x > 20) gives [10, 20] (both compares then hold), while
 *   (x < 10) ^ (x > 20) gives nothing. */
static void test_condition_shapes(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "conditions");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u8 = anvil_type_u8(ctx);
        anvil_type_t *params[] = { i32, u8 };

        anvil_func_t *shared = make_func(ctx, module, "shared", i32, params, 2);
        anvil_value_t *x = anvil_func_get_param(shared, 0);
        anvil_block_t *both = anvil_block_create(shared, "both");
        anvil_block_t *other = anvil_block_create(shared, "other");
        anvil_instr_t *dispatch = anvil_build_switch(ctx, x, other);
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 3), both);
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 5), both);
        anvil_set_insert_point(ctx, both);
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 3), "is3"), i32, "is3.int"));
        anvil_set_insert_point(ctx, other);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 2));
        anvil_pass_known_bits(shared);
        CHECK(valid(shared) && count_op(shared, ANVIL_OP_CMP_EQ) == 1, "two cases into one block do not fix the selector there");

        anvil_func_t *excluded = make_func(ctx, module, "excluded", i32, params, 2);
        anvil_value_t *b = anvil_func_get_param(excluded, 1);
        guard(ctx, excluded, anvil_build_cmp_ne(ctx, b, anvil_const_u8(ctx, 0), "nonzero"));
        guard(ctx, excluded, anvil_build_cmp_ne(ctx, b, anvil_const_u8(ctx, 255), "not.full"));
        guard(ctx, excluded, anvil_build_cmp_ne(ctx, b, anvil_const_u8(ctx, 5), "not5"));
        anvil_value_t *excluded_tests[] = { anvil_build_cmp_uge(ctx, b, anvil_const_u8(ctx, 1), "low"),
                                            anvil_build_cmp_ule(ctx, b, anvil_const_u8(ctx, 254), "high"),
                                            anvil_build_cmp_ugt(ctx, b, anvil_const_u8(ctx, 5), "above5") };
        return_all(ctx, excluded_tests, 3);
        CHECK(folded_result(excluded) == -1 && count_op(excluded, ANVIL_OP_CMP_UGE) == 0 && count_op(excluded, ANVIL_OP_CMP_ULE) == 0 &&
              count_op(excluded, ANVIL_OP_CMP_UGT) == 1,
              "x != k excludes k at the range ends only");

        anvil_func_t *nested = make_func(ctx, module, "nested", i32, params, 2);
        x = anvil_func_get_param(nested, 0);
        anvil_value_t *below = anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 10), "below");
        anvil_value_t *above = anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 20), "above");
        guard(ctx, nested, anvil_build_not(ctx, anvil_build_or(ctx, below, above, "outside"), "inside"));
        anvil_value_t *nested_tests[] = { anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 10), "low"),
                                          anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, 20), "high") };
        return_all(ctx, nested_tests, 2);
        CHECK(folded_result(nested) == 1, "a negated OR of compares bounds both ends");

        anvil_func_t *exclusive = make_func(ctx, module, "exclusive", i32, params, 2);
        x = anvil_func_get_param(exclusive, 0);
        below = anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 10), "below");
        above = anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 20), "above");
        guard(ctx, exclusive, anvil_build_xor(ctx, below, above, "either"));
        anvil_value_t *exclusive_tests[] = { anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 10), "low") };
        return_all(ctx, exclusive_tests, 1);
        CHECK(folded_result(exclusive) == -1 && count_op(exclusive, ANVIL_OP_CMP_GE) == 1, "an XOR of compares bounds nothing");

        CHECK(generate(module), "generate the condition shapes");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A count of a value its guard bounds away from zero (x u> 5) and one of a
 * loop PHI each of whose edges carries a nonzero value: codegen
 * preparation marks both operands nonzero. */
static void test_nonzero_counts(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "counts");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = { u32 };
        anvil_func_t *func = make_func(ctx, module, "counts", u32, params, 1);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_block_t *inside = anvil_block_create(func, "inside");
        anvil_block_t *outside = anvil_block_create(func, "outside");
        anvil_block_t *loop = anvil_block_create(func, "loop");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_build_br_cond(ctx, anvil_build_cmp_ugt(ctx, x, anvil_const_u32(ctx, 5), "large"), inside, outside);
        anvil_set_insert_point(ctx, outside);
        anvil_build_ret(ctx, anvil_const_u32(ctx, 0));
        anvil_set_insert_point(ctx, inside);
        anvil_value_t *first = anvil_build_cttz(ctx, x, "first");
        anvil_build_br(ctx, loop);
        anvil_set_insert_point(ctx, loop);
        anvil_value_t *bits = anvil_build_phi(ctx, u32, "bits");
        anvil_value_t *count = anvil_build_ctlz(ctx, bits, "count");
        anvil_value_t *rest = anvil_build_and(ctx, bits, anvil_build_sub(ctx, bits, anvil_const_u32(ctx, 1), "less"), "rest");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, rest, anvil_const_u32(ctx, 0), "more"), loop, done);
        anvil_phi_add_incoming(bits, x, inside);
        anvil_phi_add_incoming(bits, rest, loop);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_build_add(ctx, first, count, "total"));
        CHECK(valid(func) && anvil_opt_prepare_codegen(module) && valid(func), "prepare the counts");
        const anvil_instr_t *trailing = first->data.instr;
        const anvil_instr_t *leading = count->data.instr;
        CHECK(trailing->operand_nonzero && leading->operand_nonzero, "a guard's bound and a PHI's nonzero edges mark the count operands nonzero");
        CHECK(generate(module), "generate the counts");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Codegen preparation over a loop and a switch may fail at any allocation:
 * the functions stay verified. */
static void test_prepare_allocation_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 4000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "prepare");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = make_func(ctx, module, "prepare", i64, params, 1);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_block_t *header = anvil_block_create(func, "header");
        anvil_block_t *body = anvil_block_create(func, "body");
        anvil_block_t *done = anvil_block_create(func, "done");
        anvil_block_t *three = anvil_block_create(func, "three");
        anvil_block_t *other = anvil_block_create(func, "other");
        anvil_instr_t *dispatch = anvil_build_switch(ctx, x, other);
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 3), three);
        anvil_set_insert_point(ctx, three);
        anvil_build_ret(ctx, anvil_build_sext(ctx, x, i64, "three.wide"));
        anvil_set_insert_point(ctx, other);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_const_i32(ctx, 100), "more"), body, done);
        anvil_set_insert_point(ctx, body);
        anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "next");
        anvil_build_br(ctx, header);
        anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), other);
        anvil_phi_add_incoming(i, next, body);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_build_sext(ctx, i, i64, "wide"));
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = anvil_opt_prepare_codegen(module);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        CHECK(valid(func), "codegen preparation leaves verified IR when an allocation fails");
        if (completed)
            CHECK(count_op(func, ANVIL_OP_SEXT) == 0 && count_op(func, ANVIL_OP_ZEXT) == 2,
                  "the counter's extension and the case's (the selector is 3 there) become zero extensions");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "codegen preparation completes once allocations succeed");
}

/* Guards through extensions, masks and negations by XOR, and a select
 * narrowed by its own condition:
 *   (long)x >= 0 && (long)x < 10 puts x in [0, 9];
 *   (u & 0xf0) == 0x30 makes bits 4 and 5 of u one, so u u>= 0x30;
 *   (x < 10) ^ 1 holding gives x >= 10;
 *   x < 10 ? x : 10 is at most 10. */
static void test_guard_operands(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "operands");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i32, u32 };

        anvil_func_t *extended = make_func(ctx, module, "extended", i32, params, 2);
        anvil_value_t *x = anvil_func_get_param(extended, 0);
        anvil_value_t *wide = anvil_build_sext(ctx, x, i64, "wide");
        guard(ctx, extended, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, wide, anvil_const_i64(ctx, 0), "wide.low"),
                                             anvil_build_cmp_lt(ctx, wide, anvil_const_i64(ctx, 10), "wide.high"), "wide.in"));
        anvil_value_t *extended_tests[] = { anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 0), "low"),
                                            anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 10), "high") };
        return_all(ctx, extended_tests, 2);
        CHECK(folded_result(extended) == 1, "a compare of a sign extension bounds its source");

        anvil_func_t *masked = make_func(ctx, module, "masked", i32, params, 2);
        anvil_value_t *u = anvil_func_get_param(masked, 1);
        guard(ctx, masked, anvil_build_cmp_eq(ctx, anvil_build_and(ctx, u, anvil_const_u32(ctx, 0xf0), "nibble"), anvil_const_u32(ctx, 0x30), "is3x"));
        anvil_value_t *masked_tests[] = { anvil_build_cmp_uge(ctx, u, anvil_const_u32(ctx, 0x30), "at.least") };
        return_all(ctx, masked_tests, 1);
        CHECK(folded_result(masked) == 1, "a mask compared for equality fixes the bits it keeps");

        anvil_func_t *flipped = make_func(ctx, module, "flipped", i32, params, 2);
        x = anvil_func_get_param(flipped, 0);
        guard(ctx, flipped, anvil_build_xor(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 10), "small"), anvil_const_i1(ctx, true), "large"));
        anvil_value_t *flipped_tests[] = { anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 5), "above5") };
        return_all(ctx, flipped_tests, 1);
        CHECK(folded_result(flipped) == 1, "a condition XOR true is its negation");

        anvil_func_t *clamped = make_func(ctx, module, "clamped", i32, params, 2);
        x = anvil_func_get_param(clamped, 0);
        anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 10), "small"), x, anvil_const_i32(ctx, 10), "chosen");
        anvil_value_t *clamped_tests[] = { anvil_build_cmp_le(ctx, chosen, anvil_const_i32(ctx, 10), "high"),
                                           anvil_build_cmp_ge(ctx, chosen, anvil_const_i32(ctx, 0), "low") };
        return_all(ctx, clamped_tests, 2);
        CHECK(folded_result(clamped) == -1 && count_op(clamped, ANVIL_OP_CMP_LE) == 0 && count_op(clamped, ANVIL_OP_CMP_GE) == 1,
              "a select's arm is narrowed by its condition; nothing bounds it below");

        CHECK(generate(module), "generate the guard operands");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Bounds of operations on ranges:
 *   an exact truncation to i8 of a zero-extended byte is non-negative (the
 *   source is the result's sign extension), a plain one is not;
 *   x in [-3, 2] times y in [-4, 5] lies in [-15, 12] (the corners);
 *   a no-wrap x * 3 of x >= 0 is non-negative;
 *   x in [-100, 100] shifted right arithmetically by 2 lies in [-25, 25];
 *   CTLZ of u in [1, 255] lies in [24, 31], CTPOP of a byte is at most 8,
 *   and the saturating sum of two nibbles at most 30. */
static void test_operation_ranges(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "operations");
        anvil_type_t *i32 = anvil_type_i32(ctx), *u32 = anvil_type_u32(ctx), *i64 = anvil_type_i64(ctx), *i8 = anvil_type_i8(ctx), *u8 = anvil_type_u8(ctx);
        anvil_type_t *params[] = { i32, i32, u32, u8 };

        anvil_func_t *exact = make_func(ctx, module, "exact", i32, params, 4);
        anvil_value_t *wide = anvil_build_zext(ctx, anvil_func_get_param(exact, 3), i64, "wide");
        anvil_value_t *kept = anvil_build_trunc(ctx, wide, i8, "kept");
        anvil_set_no_wrap(kept, true);
        anvil_value_t *plain = anvil_build_trunc(ctx, wide, i8, "plain");
        anvil_value_t *exact_tests[] = { anvil_build_cmp_ge(ctx, kept, anvil_const_i8(ctx, 0), "kept.sign"),
                                         anvil_build_cmp_ge(ctx, plain, anvil_const_i8(ctx, 0), "plain.sign") };
        return_all(ctx, exact_tests, 2);
        CHECK(folded_result(exact) == -1 && count_op(exact, ANVIL_OP_CMP_GE) == 1, "an exact truncation keeps its source's range, a plain one wraps");

        anvil_func_t *products = make_func(ctx, module, "products", i32, params, 4);
        anvil_value_t *x = anvil_func_get_param(products, 0);
        anvil_value_t *y = anvil_func_get_param(products, 1);
        guard(ctx, products, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, -3), "x.low"),
                                             anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, 2), "x.high"), "x.in"));
        guard(ctx, products, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, y, anvil_const_i32(ctx, -4), "y.low"),
                                             anvil_build_cmp_le(ctx, y, anvil_const_i32(ctx, 5), "y.high"), "y.in"));
        anvil_value_t *product = anvil_build_mul(ctx, x, y, "product");
        anvil_value_t *product_tests[] = { anvil_build_cmp_ge(ctx, product, anvil_const_i32(ctx, -15), "p.low"),
                                           anvil_build_cmp_le(ctx, product, anvil_const_i32(ctx, 12), "p.high"),
                                           anvil_build_cmp_lt(ctx, product, anvil_const_i32(ctx, 12), "p.below") };
        return_all(ctx, product_tests, 3);
        CHECK(folded_result(products) == -1 && count_op(products, ANVIL_OP_CMP_LT) == 1, "a product's bounds are its corners' and no tighter");

        anvil_func_t *flagged = make_func(ctx, module, "flagged_product", i32, params, 4);
        x = anvil_func_get_param(flagged, 0);
        guard(ctx, flagged, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 0), "x.low"));
        anvil_value_t *triple = anvil_build_mul(ctx, x, anvil_const_i32(ctx, 3), "triple");
        anvil_set_no_wrap(triple, true);
        anvil_value_t *flagged_tests[] = { anvil_build_cmp_ge(ctx, triple, anvil_const_i32(ctx, 0), "t.low") };
        return_all(ctx, flagged_tests, 1);
        CHECK(folded_result(flagged) == 1, "a no-wrap product of non-negative values is non-negative");

        anvil_func_t *counts = make_func(ctx, module, "counts", i32, params, 4);
        x = anvil_func_get_param(counts, 0);
        anvil_value_t *u = anvil_func_get_param(counts, 2);
        anvil_value_t *b = anvil_func_get_param(counts, 3);
        guard(ctx, counts, anvil_build_and(ctx, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, -100), "x.low"),
                                           anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, 100), "x.high"), "x.in"));
        guard(ctx, counts, anvil_build_and(ctx, anvil_build_cmp_uge(ctx, u, anvil_const_u32(ctx, 1), "u.low"),
                                           anvil_build_cmp_ule(ctx, u, anvil_const_u32(ctx, 255), "u.high"), "u.in"));
        anvil_value_t *quarter = anvil_build_sar(ctx, x, anvil_const_i32(ctx, 2), "quarter");
        anvil_value_t *leading = anvil_build_ctlz(ctx, u, "leading");
        anvil_value_t *ones = anvil_build_ctpop(ctx, anvil_build_and(ctx, u, anvil_const_u32(ctx, 0xff), "byte"), "ones");
        anvil_value_t *nibble = anvil_build_and(ctx, b, anvil_const_u8(ctx, 0xf), "nibble");
        anvil_value_t *saturated = anvil_build_saturating(ctx, ANVIL_OP_ADD_SAT_U, nibble, nibble, "saturated");
        anvil_value_t *count_tests[] = { anvil_build_cmp_ge(ctx, quarter, anvil_const_i32(ctx, -25), "q.low"),
                                         anvil_build_cmp_le(ctx, quarter, anvil_const_i32(ctx, 25), "q.high"),
                                         anvil_build_cmp_uge(ctx, leading, anvil_const_u32(ctx, 24), "l.low"),
                                         anvil_build_cmp_ule(ctx, leading, anvil_const_u32(ctx, 31), "l.high"),
                                         anvil_build_cmp_ule(ctx, ones, anvil_const_u32(ctx, 8), "o.high"),
                                         anvil_build_cmp_ule(ctx, saturated, anvil_const_u8(ctx, 30), "s.high") };
        return_all(ctx, count_tests, 6);
        CHECK(folded_result(counts) == 1, "arithmetic shifts, counts and saturating sums have the bounds of their operands' ends");

        CHECK(generate(module), "generate the operation ranges");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Edges that give no guard, and PHIs read on guarded edges:
 *   br c, B, B tells B nothing of c;
 *   a switch whose default and a case share a block tells it nothing;
 *   a PHI of x from a switch's case 5 edge and from the true edge of
 *   x < 0 is below 6. */
static void test_edge_shapes(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "edges");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32 };

        anvil_func_t *twice = make_func(ctx, module, "twice", i32, params, 1);
        anvil_value_t *x = anvil_func_get_param(twice, 0);
        anvil_block_t *both = anvil_block_create(twice, "both");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 10), "small"), both, both);
        anvil_set_insert_point(ctx, both);
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 20), "smaller"), i32, "smaller.int"));
        anvil_pass_known_bits(twice);
        CHECK(valid(twice) && count_op(twice, ANVIL_OP_CMP_LT) == 2, "a branch with both edges into one block guards nothing");

        anvil_func_t *shared = make_func(ctx, module, "shared_default", i32, params, 1);
        x = anvil_func_get_param(shared, 0);
        anvil_block_t *rest = anvil_block_create(shared, "rest");
        anvil_block_t *five = anvil_block_create(shared, "five");
        anvil_instr_t *dispatch = anvil_build_switch(ctx, x, rest);
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 3), rest);
        anvil_switch_add_case(dispatch, anvil_const_i32(ctx, 5), five);
        anvil_set_insert_point(ctx, five);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 5));
        anvil_set_insert_point(ctx, rest);
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, x, anvil_const_i32(ctx, 3), "is3"), i32, "is3.int"));
        anvil_pass_known_bits(shared);
        CHECK(valid(shared) && count_op(shared, ANVIL_OP_CMP_EQ) == 1, "a block a default and a case share learns nothing");

        anvil_func_t *joined = make_func(ctx, module, "joined", i32, params, 1);
        x = anvil_func_get_param(joined, 0);
        anvil_block_t *other = anvil_block_create(joined, "other");
        anvil_block_t *join = anvil_block_create(joined, "join");
        anvil_block_t *none = anvil_block_create(joined, "none");
        anvil_instr_t *cases = anvil_build_switch(ctx, x, other);
        anvil_switch_add_case(cases, anvil_const_i32(ctx, 5), join);
        anvil_set_insert_point(ctx, other);
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "negative"), join, none);
        anvil_set_insert_point(ctx, none);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        anvil_set_insert_point(ctx, join);
        anvil_value_t *merged = anvil_build_phi(ctx, i32, "merged");
        anvil_phi_add_incoming(merged, x, joined->entry);
        anvil_phi_add_incoming(merged, x, other);
        anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, merged, anvil_const_i32(ctx, 6), "below6"), i32, "below6.int"));
        CHECK(valid(joined) && anvil_pass_known_bits(joined) == ANVIL_PASS_RUN_CHANGED && valid(joined) && count_op(joined, ANVIL_OP_CMP_LT) == 1,
              "a PHI reads each incoming value refined by the case or branch on its edge");

        CHECK(generate(module), "generate the edge shapes");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Codegen preparation on every target: a sext of a value its guard keeps
 * non-negative becomes a zext, one of a value that may be negative stays. */
static void test_prepared_extensions(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "extensions");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *func = make_func(ctx, module, "extensions", i64, params, 1);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *any = anvil_build_sext(ctx, x, i64, "any");
        anvil_block_t *inside = anvil_block_create(func, "inside");
        anvil_block_t *outside = anvil_block_create(func, "outside");
        anvil_build_br_cond(ctx, anvil_build_cmp_ge(ctx, x, anvil_const_i32(ctx, 0), "nonnegative"), inside, outside);
        anvil_set_insert_point(ctx, outside);
        anvil_build_ret(ctx, any);
        anvil_set_insert_point(ctx, inside);
        anvil_build_ret(ctx, anvil_build_add(ctx, anvil_build_sext(ctx, x, i64, "known"), any, "sum"));
        CHECK(valid(func) && anvil_opt_prepare_codegen(module) && valid(func) && count_op(func, ANVIL_OP_SEXT) == 1 &&
              count_op(func, ANVIL_OP_ZEXT) == 1,
              "a sign extension of a non-negative value is a zero extension; another stays");
        CHECK(generate(module), "generate the prepared extensions");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* if (x > 100) { if (x != 101) { ... `nest` nested tests x != 100 + k ...
 * return x > 100 + nest } } else return x > 100. */
static anvil_func_t *build_guard_chain(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, int nest)
{
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_func_t *func = make_func(ctx, module, name, i32, params, 1);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_block_t *inner = anvil_block_create(func, "inner");
    anvil_block_t *other = anvil_block_create(func, "other");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 100), "large"), inner, other);
    anvil_set_insert_point(ctx, other);
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 100), "still.large"), i32, "other.int"));
    anvil_set_insert_point(ctx, inner);
    for (int k = 1; k <= nest; k++) {
        anvil_block_t *deeper = anvil_block_create(func, "deeper");
        anvil_block_t *leave = anvil_block_create(func, "outside");
        anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, anvil_const_i32(ctx, 100 + k), "skip"), deeper, leave);
        anvil_set_insert_point(ctx, leave);
        anvil_build_ret(ctx, anvil_const_i32(ctx, k));
        anvil_set_insert_point(ctx, deeper);
    }
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 100 + nest), "past"), i32, "past.int"));
    return func;
}

/* Many guards on one value.  Below 12 nested tests every guard applies, so
 * x > 112 holds at the bottom; the other side of the first test reads its
 * guard past the nest's records.  Below 30 only the 16 nearest guards
 * apply, so x > 130 stays at the bottom (the bound that keeps a query
 * short), while the other side still reads its guard. */
static void test_guard_chains(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "chains");
        anvil_func_t *shallow = build_guard_chain(ctx, module, "shallow", 12);
        anvil_func_t *deep = build_guard_chain(ctx, module, "deep", 30);
        CHECK(valid(shallow) && anvil_pass_known_bits(shallow) == ANVIL_PASS_RUN_CHANGED && valid(shallow) && count_op(shallow, ANVIL_OP_CMP_GT) == 1,
              "every guard of a short nest reaches its bottom, and the other side reads its own");
        CHECK(valid(deep) && anvil_pass_known_bits(deep) == ANVIL_PASS_RUN_CHANGED && valid(deep) && count_op(deep, ANVIL_OP_CMP_GT) == 2,
              "a long nest's bottom reads its nearest guards, and the other side its own");
        CHECK(generate(module), "generate the guard chains");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The 64-bit shapes C makes of 32-bit values (MCC's `(long long)(n / 10) *
 * 7`, masked products, products of narrow signed values, a compare of a
 * remainder, a widened 32-bit sum) through the whole pipeline at O2 and
 * O3: the word narrowing of known_bits and the extension distribution and
 * exact-truncation folds of strength reduction reach a fixpoint on every
 * target. */
static void build_wide_shapes(anvil_ctx_t *ctx, anvil_module_t *module)
{
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx), *u32 = anvil_type_u32(ctx);
    anvil_type_t *one[] = { i32 };
    anvil_func_t *tenth = make_func(ctx, module, "tenth", i64, one, 1);
    anvil_value_t *n = anvil_func_get_param(tenth, 0);
    anvil_block_t *negative = anvil_block_create(tenth, "negative");
    anvil_block_t *positive = anvil_block_create(tenth, "positive");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 0), "is.negative"), negative, positive);
    anvil_set_insert_point(ctx, negative);
    anvil_build_ret(ctx, anvil_const_i64(ctx, 0));
    anvil_set_insert_point(ctx, positive);
    anvil_value_t *quotient = anvil_build_sext(ctx, anvil_build_sdiv(ctx, n, anvil_const_i32(ctx, 10), "quotient"), i64, "wide");
    anvil_value_t *scaled = anvil_build_mul(ctx, quotient, anvil_const_i64(ctx, 7), "scaled");
    anvil_set_no_wrap(scaled, true);
    anvil_build_ret(ctx, scaled);

    anvil_type_t *pair[] = { u64, u64 };
    anvil_func_t *product = make_func(ctx, module, "product", u64, pair, 2);
    anvil_value_t *a = anvil_build_and(ctx, anvil_func_get_param(product, 0), anvil_const_u64(ctx, 0xffff), "a");
    anvil_value_t *b = anvil_build_and(ctx, anvil_func_get_param(product, 1), anvil_const_u64(ctx, 0xffff), "b");
    anvil_build_ret(ctx, anvil_build_mul(ctx, a, b, "product"));

    anvil_type_t *signed_pair[] = { i64, i64 };
    anvil_func_t *mixed = make_func(ctx, module, "mixed", i64, signed_pair, 2);
    anvil_value_t *s16 = anvil_build_sext(ctx, anvil_build_trunc(ctx, anvil_func_get_param(mixed, 0), anvil_type_i16(ctx), "s16"), i32, "s16.int");
    anvil_value_t *s8 = anvil_build_sext(ctx, anvil_build_trunc(ctx, anvil_func_get_param(mixed, 1), anvil_type_i8(ctx), "s8"), i32, "s8.int");
    anvil_value_t *narrow = anvil_build_mul(ctx, s16, s8, "narrow");
    anvil_set_no_wrap(narrow, true);
    anvil_build_ret(ctx, anvil_build_sext(ctx, narrow, i64, "mixed"));

    anvil_func_t *less = make_func(ctx, module, "less", i32, signed_pair, 2);
    anvil_value_t *x = anvil_func_get_param(less, 0);
    anvil_value_t *c = anvil_build_smod(ctx, anvil_func_get_param(less, 1), anvil_const_i64(ctx, 101), "c");
    anvil_block_t *inside = anvil_block_create(less, "inside");
    anvil_block_t *outside = anvil_block_create(less, "outside");
    anvil_value_t *low = anvil_build_cmp_lt(ctx, x, anvil_const_i64(ctx, INT32_MIN), "low");
    anvil_value_t *high = anvil_build_cmp_gt(ctx, x, anvil_const_i64(ctx, INT32_MAX), "high");
    anvil_build_br_cond(ctx, anvil_build_or(ctx, low, high, "out"), outside, inside);
    anvil_set_insert_point(ctx, outside);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 9));
    anvil_set_insert_point(ctx, inside);
    anvil_value_t *lt = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, x, c, "lt"), i32, "lt.int");
    anvil_value_t *le = anvil_build_zext(ctx, anvil_build_cmp_le(ctx, x, c, "le"), i32, "le.int");
    anvil_build_ret(ctx, anvil_build_add(ctx, lt, anvil_build_shl(ctx, le, anvil_const_i32(ctx, 1), "le2"), "less"));

    anvil_type_t *halves[] = { u32, u32 };
    anvil_func_t *sum = make_func(ctx, module, "sum", u64, halves, 2);
    anvil_value_t *hx = anvil_build_and(ctx, anvil_func_get_param(sum, 0), anvil_const_u32(ctx, 0xffff), "hx");
    anvil_value_t *hy = anvil_build_and(ctx, anvil_func_get_param(sum, 1), anvil_const_u32(ctx, 0xffff), "hy");
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_add(ctx, hx, hy, "sum"), u64, "wide.sum"));
}

static void test_wide_shapes_converge(void)
{
    static const anvil_opt_level_t levels[] = { ANVIL_OPT_STANDARD, ANVIL_OPT_AGGRESSIVE };
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++)
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
            anvil_ctx_set_opt_level(ctx, levels[l]);
            anvil_module_t *module = anvil_module_create(ctx, "wide_shapes");
            build_wide_shapes(ctx, module);
            for (anvil_func_t *func = module->funcs; func; func = func->next)
                CHECK(valid(func), "the wide shapes build verified IR");
            CHECK(generate(module), "the pipeline converges on 64-bit operations of 32-bit values");
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* d = zext((y & 7) u< 8) is the constant 1; (q & 0xffffffff) / d, narrowed
 * to the word, divides by that constant, not by the compare folding
 * erases. */
static void test_narrowed_constant_operand(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "erased");
        anvil_type_t *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = { u64, u64 };
        anvil_func_t *func = make_func(ctx, module, "erased", u64, params, 2);
        anvil_value_t *small = anvil_build_and(ctx, anvil_func_get_param(func, 1), anvil_const_u64(ctx, 7), "small");
        anvil_value_t *d = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, small, anvil_const_u64(ctx, 8), "always"), u64, "d");
        anvil_value_t *q = anvil_build_and(ctx, anvil_func_get_param(func, 0), anvil_const_u64(ctx, 0xffffffffu), "q");
        anvil_build_ret(ctx, anvil_build_udiv(ctx, q, d, "quotient"));
        CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "a narrowed division by a folded value stays verified");
        CHECK(generate(module), "generate the division by a folded value");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The word narrowing keeps what does not fit: sext(i32 x) / -1 (INT_MIN /
 * -1 overflows the word) and (x & 0xffffffff) * (y & 0xffff) (a 48-bit
 * product) stay 64-bit, while sext(i32 x) / 7, a signed compare of
 * sign-extended values and an equality of them typed unsigned (whose
 * unsigned facts span the whole type; the signed ones fit) are done in
 * the word. */
static void test_narrow_to_word_limits(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "limits");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx);
        anvil_type_t *params[] = { i32, i32, u64, u64 };
        anvil_func_t *func = make_func(ctx, module, "limits", i64, params, 4);
        anvil_value_t *x = anvil_build_sext(ctx, anvil_func_get_param(func, 0), i64, "x");
        anvil_value_t *y = anvil_build_sext(ctx, anvil_func_get_param(func, 1), i64, "y");
        anvil_value_t *negated = anvil_build_sdiv(ctx, x, anvil_const_i64(ctx, -1), "negated");
        anvil_value_t *seventh = anvil_build_sdiv(ctx, x, anvil_const_i64(ctx, 7), "seventh");
        anvil_value_t *wide_a = anvil_build_and(ctx, anvil_func_get_param(func, 2), anvil_const_u64(ctx, 0xffffffffu), "wide.a");
        anvil_value_t *wide_b = anvil_build_and(ctx, anvil_func_get_param(func, 3), anvil_const_u64(ctx, 0xffff), "wide.b");
        anvil_value_t *product = anvil_build_bitcast(ctx, anvil_build_mul(ctx, wide_a, wide_b, "product"), i64, "product.signed");
        anvil_value_t *below = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, x, y, "below"), i64, "below.int");
        anvil_value_t *ux = anvil_build_bitcast(ctx, x, u64, "ux");
        anvil_value_t *uy = anvil_build_bitcast(ctx, y, u64, "uy");
        anvil_value_t *same = anvil_build_zext(ctx, anvil_build_cmp_eq(ctx, ux, uy, "same"), i64, "same.int");
        anvil_value_t *total = anvil_build_add(ctx, anvil_build_add(ctx, negated, seventh, "ns"), anvil_build_add(ctx, product, below, "pb"), "nspb");
        anvil_build_ret(ctx, anvil_build_add(ctx, total, same, "total"));
        CHECK(valid(func), "the word-narrowing limits build verified IR");
        CHECK(anvil_pass_known_bits(func) != ANVIL_PASS_RUN_ERROR && valid(func), "the word-narrowing limits run");
        bool pair = word_pair_target(arches[a]);
        CHECK(anvil_type_bit_width(negated->type) == 64 && negated->data.instr->op == ANVIL_OP_SDIV, "x / -1 stays a 64-bit division");
        CHECK(product->data.instr->operands[0]->data.instr->op == ANVIL_OP_MUL, "a 48-bit product stays a 64-bit multiply");
        CHECK(seventh->data.instr->op == (pair ? ANVIL_OP_SEXT : ANVIL_OP_SDIV), "x / 7 is a word division where the word is narrower");
        const anvil_instr_t *less = below->data.instr->operands[0]->data.instr;
        const anvil_instr_t *equal = same->data.instr->operands[0]->data.instr;
        CHECK((anvil_type_bit_width(less->operands[0]->type) == 32) == pair, "a signed compare of sign-extended values is a word compare");
        CHECK((anvil_type_bit_width(equal->operands[0]->type) == 32) == pair, "an unsigned equality of sign-extended values is a word compare");
        CHECK(generate(module), "generate the word-narrowing limits");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Under x > 10, a branch on x > 3 and a select on x < 0 have constant
 * conditions; the conditions are folded where they are read. */
static void test_condition_folds(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "conditions");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32, i32 };
        anvil_func_t *func = make_func(ctx, module, "conditions", i32, params, 2);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *y = anvil_func_get_param(func, 1);
        anvil_block_t *above = anvil_block_create(func, "above");
        anvil_block_t *other = anvil_block_create(func, "other");
        anvil_block_t *taken = anvil_block_create(func, "taken");
        anvil_block_t *skipped = anvil_block_create(func, "skipped");
        anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 10), "over"), above, other);
        anvil_set_insert_point(ctx, other);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        anvil_set_insert_point(ctx, above);
        anvil_value_t *branch_test = anvil_build_cmp_gt(ctx, x, anvil_const_i32(ctx, 3), "over3");
        anvil_build_br_cond(ctx, branch_test, taken, skipped);
        anvil_set_insert_point(ctx, skipped);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 1));
        anvil_set_insert_point(ctx, taken);
        anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "negative"), y, x, "chosen");
        anvil_build_ret(ctx, chosen);
        CHECK(valid(func), "the guarded conditions build verified IR");
        CHECK(anvil_pass_known_bits(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "the guarded conditions fold");
        const anvil_instr_t *branch = above->last;
        const anvil_instr_t *select = chosen->data.instr;
        CHECK(branch->operands[0]->kind == ANVIL_VAL_CONST_INT && branch->operands[0]->data.i != 0, "x > 3 holds under x > 10");
        CHECK(select->operands[0]->kind == ANVIL_VAL_CONST_INT && select->operands[0]->data.i == 0, "x < 0 fails under x > 10");
        CHECK(generate(module), "generate the guarded conditions");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* Every allocation of the pass may fail: the function stays verified. */
static void test_allocation_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; !completed && allowance < 2000; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
        anvil_module_t *module = anvil_module_create(ctx, "failures");
        build_dominated_division(ctx, module);
        anvil_block_t *cases[4], *other;
        anvil_value_t *chosen;
        build_every_case(ctx, module, cases, &other, &chosen);
        anvil_type_t *halves[] = { anvil_type_u32(ctx) };
        anvil_func_t *scaled = make_func(ctx, module, "scaled", anvil_type_u16(ctx), halves, 1);
        anvil_value_t *low = anvil_build_and(ctx, anvil_func_get_param(scaled, 0), anvil_const_u32(ctx, 0x7ffff), "low");
        anvil_value_t *product = anvil_build_mul(ctx, low, anvil_const_u32(ctx, 0x12345678u), "product");
        anvil_value_t *raised = anvil_build_or(ctx, anvil_build_and(ctx, product, anvil_const_u32(ctx, 0xfffff), "field"), anvil_const_u32(ctx, 0xff00000),
                                               "raised");
        anvil_build_ret(ctx, anvil_build_trunc(ctx, raised, anvil_type_u16(ctx), "half"));
        build_promoted_factorial(ctx, module);
        anvil_func_t *byte = binary_func(ctx, module, "byte", anvil_type_u32(ctx));
        anvil_value_t *masked = anvil_build_or(ctx, anvil_func_get_param(byte, 0), anvil_const_u32(ctx, 0xff00), "masked");
        anvil_build_ret(ctx, anvil_build_and(ctx, masked, anvil_const_u32(ctx, 0xff), "kept"));
        anvil_test_fail_alloc_after(ctx, allowance);
        completed = true;
        for (anvil_func_t *func = module->funcs; func; func = func->next)
            completed = anvil_pass_known_bits(func) != ANVIL_PASS_RUN_ERROR && completed;
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        for (anvil_func_t *func = module->funcs; func; func = func->next)
            CHECK(valid(func), "the known-bits pass leaves verified IR when an allocation fails");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "the known-bits pass completes once allocations succeed");
}

/* u8 a * b and a * 7 (what narrowing leaves of C's promoted byte
 * products) print on every target; x86 has no two-operand byte imul. */
static void test_byte_products(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "bytes");
        anvil_type_t *u8 = anvil_type_u8(ctx);
        anvil_type_t *params[] = { u8, u8 };
        anvil_func_t *func = make_func(ctx, module, "product", u8, params, 2);
        anvil_value_t *x = anvil_func_get_param(func, 0), *y = anvil_func_get_param(func, 1);
        anvil_value_t *product = anvil_build_mul(ctx, x, y, "product");
        anvil_build_ret(ctx, anvil_build_add(ctx, product, anvil_build_mul(ctx, x, anvil_const_u8(ctx, 7), "scaled"), "sum"));
        char *assembly = NULL;
        size_t length = 0;
        CHECK(valid(func) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && !strstr(assembly, "imulb"),
              "byte products print, never as a two-operand imulb");
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* An unused load whose fault a later access of its address repeats goes:
 * a reload, and on a target where writes imply reads a store
 * (*p = (u8)(*p | 0x1ff) stores 255 and reads nothing). One followed by a
 * call, an access elsewhere or a division that may trap first, or a
 * volatile one, stays. */
static void test_repeated_faults(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        bool stores_repeat = anvil_ctx_get_arch_info(ctx)->writes_imply_reads;
        anvil_module_t *module = anvil_module_create(ctx, "faults");
        anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx);
        anvil_type_t *bytes = anvil_type_ptr(ctx, u8), *none = anvil_type_void(ctx);
        anvil_func_t *external = anvil_func_declare(module, "external", anvil_type_func(ctx, none, NULL, 0, false));
        anvil_type_t *one[] = { bytes }, *two[] = { bytes, bytes }, *divided[] = { bytes, u8, u8 };

        anvil_func_t *overwritten = make_func(ctx, module, "overwritten", none, one, 1);
        anvil_value_t *p = anvil_func_get_param(overwritten, 0);
        anvil_value_t *widened = anvil_build_zext(ctx, anvil_build_load(ctx, u8, p, "x"), u32, "widened");
        anvil_build_store(ctx, anvil_build_trunc(ctx, anvil_build_or(ctx, widened, anvil_const_u32(ctx, 0x1ff), "set"), u8, "low"), p);
        anvil_build_ret_void(ctx);

        anvil_func_t *stored = make_func(ctx, module, "stored", none, one, 1);
        p = anvil_func_get_param(stored, 0);
        anvil_build_load(ctx, u8, p, "unused");
        anvil_build_store(ctx, anvil_const_u8(ctx, 1), p);
        anvil_build_ret_void(ctx);

        anvil_func_t *reloaded = make_func(ctx, module, "reloaded", u8, one, 1);
        p = anvil_func_get_param(reloaded, 0);
        anvil_build_load(ctx, u8, p, "unused");
        anvil_build_ret(ctx, anvil_build_load(ctx, u8, p, "used"));

        anvil_func_t *called = make_func(ctx, module, "called", u8, one, 1);
        p = anvil_func_get_param(called, 0);
        anvil_build_load(ctx, u8, p, "unused");
        anvil_build_call_checked(ctx, anvil_func_get_value(external), NULL, 0, NULL, NULL);
        anvil_build_ret(ctx, anvil_build_load(ctx, u8, p, "used"));

        anvil_func_t *elsewhere = make_func(ctx, module, "elsewhere", u8, two, 2);
        anvil_build_load(ctx, u8, anvil_func_get_param(elsewhere, 0), "unused");
        anvil_build_ret(ctx, anvil_build_load(ctx, u8, anvil_func_get_param(elsewhere, 1), "used"));

        anvil_func_t *trapping = make_func(ctx, module, "trapping", u8, divided, 3);
        p = anvil_func_get_param(trapping, 0);
        anvil_build_load(ctx, u8, p, "unused");
        anvil_value_t *quotient = anvil_build_udiv(ctx, anvil_func_get_param(trapping, 1), anvil_func_get_param(trapping, 2), "quotient");
        anvil_build_ret(ctx, anvil_build_add(ctx, quotient, anvil_build_load(ctx, u8, p, "used"), "sum"));

        anvil_func_t *observed = make_func(ctx, module, "observed", u8, one, 1);
        p = anvil_func_get_param(observed, 0);
        anvil_memory_access_t access = { .alignment = 0, .is_volatile = true };
        anvil_build_load_ex(ctx, u8, p, &access, "unused");
        anvil_build_ret(ctx, anvil_build_load(ctx, u8, p, "used"));

        anvil_func_t *alone[] = { stored, reloaded, called, elsewhere, trapping, observed };
        for (size_t f = 0; f < sizeof(alone) / sizeof(alone[0]); f++)
            CHECK(anvil_pass_dce(alone[f]) != ANVIL_PASS_RUN_ERROR && valid(alone[f]), "dead code elimination keeps the fault shapes valid");
        CHECK(count_op(stored, ANVIL_OP_LOAD) == (stores_repeat ? 0u : 1u), "a store repeats a load's fault where writes imply reads");
        CHECK(count_op(reloaded, ANVIL_OP_LOAD) == 1, "the reload repeats the unused load's fault");
        CHECK(count_op(called, ANVIL_OP_LOAD) == 2, "a call between keeps the load");
        CHECK(count_op(elsewhere, ANVIL_OP_LOAD) == 2, "an access of another address keeps the load");
        CHECK(count_op(trapping, ANVIL_OP_LOAD) == 2, "a division that may trap between keeps the load");
        CHECK(count_op(observed, ANVIL_OP_LOAD) == 2, "a volatile load stays");
        CHECK(generate(module), "the fault shapes generate");
        CHECK(count_op(overwritten, ANVIL_OP_LOAD) == (stores_repeat ? 0u : 1u) && count_op(overwritten, ANVIL_OP_STORE) == 1,
              "the store of a constant repeats the overwritten load's fault where writes imply reads");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The value of straight-line bitwise `value` of the parameter `u`, or of
 * another operation (~0: not evaluated). */
static uint64_t bitwise_value(const anvil_value_t *value, uint64_t u)
{
    if (value->kind == ANVIL_VAL_CONST_INT)
        return value->data.u & 0xffffffffu;
    if (value->kind != ANVIL_VAL_INSTR)
        return u;
    const anvil_instr_t *instr = value->data.instr;
    if (instr->num_operands != 2)
        return ~(uint64_t)0;
    uint64_t left = bitwise_value(instr->operands[0], u), right = bitwise_value(instr->operands[1], u);
    switch (instr->op) {
    case ANVIL_OP_AND:
        return left & right;
    case ANVIL_OP_OR:
        return left | right;
    case ANVIL_OP_XOR:
        return left ^ right;
    default:
        return ~(uint64_t)0;
    }
}

/* ((u & ~8) | 1 | 8) & ~8 is (u & ~8) | 1: redirecting the readers of
 * u & ~8 to u, then those of | 8 to | 1, leaves the last mask reading a
 * value whose bit 3 its facts no longer describe, so that mask stays
 * until the facts are solved again. */
static void test_redirect_chain(void)
{
    static const uint64_t inputs[] = { 0, 1, 8, 9, 0xff, 0xfffffff7u, 0xffffffffu };
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "chain");
        anvil_type_t *u32 = anvil_type_u32(ctx);
        anvil_type_t *params[] = { u32 };
        anvil_func_t *func = make_func(ctx, module, "chain", u32, params, 1);
        anvil_value_t *u = anvil_func_get_param(func, 0);
        anvil_value_t *cleared = anvil_build_and(ctx, u, anvil_const_u32(ctx, 0xfffffff7u), "cleared");
        anvil_value_t *low = anvil_build_or(ctx, cleared, anvil_const_u32(ctx, 1), "low");
        anvil_value_t *raised = anvil_build_or(ctx, low, anvil_const_u32(ctx, 8), "raised");
        anvil_build_ret(ctx, anvil_build_and(ctx, raised, anvil_const_u32(ctx, 0xfffffff7u), "result"));
        for (int run = 0; run < 4; run++)
            CHECK(anvil_pass_known_bits(func) != ANVIL_PASS_RUN_ERROR && anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR && valid(func),
                  "the bitwise chain stays valid");
        const anvil_value_t *returned = NULL;
        for (const anvil_block_t *block = func->blocks; block; block = block->next)
            if (block->last && block->last->op == ANVIL_OP_RET && block->last->num_operands == 1)
                returned = block->last->operands[0];
        bool same = returned != NULL;
        for (size_t k = 0; same && k < sizeof(inputs) / sizeof(inputs[0]); k++)
            same = bitwise_value(returned, inputs[k]) == ((inputs[k] & 0xfffffff7u) | 1);
        CHECK(same, "((u & ~8) | 1 | 8) & ~8 keeps computing (u & ~8) | 1");
        CHECK(generate(module), "the bitwise chain generates");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* The immediates each target's operations take (anvil_ctx_operation_immediate),
 * the hook demanded-bits constants are chosen by, with the CPU features
 * that gate them. */
static void test_operation_immediates(void)
{
    struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        anvil_op_t op;
        int64_t value;
        unsigned bits;
        bool expected;
        const char *what;
    } cases[] = {
        { ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_OP_ADD, -1, 64, true, "x86-64 adds a sign-extended imm32" },
        { ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, ANVIL_OP_ADD, 0x80000000ll, 64, false, "x86-64 has no 64-bit add of 2^31" },
        { ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, ANVIL_OP_AND, 0x123456789ll, 64, true, "i386 masks each word of a pair" },
        { ANVIL_ARCH_X86, ANVIL_CPU_GENERIC, ANVIL_OP_MUL, 3, 64, false, "i386 multiplies pairs in registers" },
        { ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, ANVIL_OP_AND, 7, 32, true, "ARM64 takes a bitmask immediate" },
        { ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, ANVIL_OP_AND, 5, 32, false, "ARM64 has no bitmask immediate 5" },
        { ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, ANVIL_OP_AND, (int64_t)0xffffffff00000000ull, 64, true, "PowerPC masks by a rotate" },
        { ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, ANVIL_OP_OR, 0x12345, 64, false, "PowerPC ors 16 bits" },
        { ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, ANVIL_OP_AND, 1, 64, false, "PowerPC 32 has no 64-bit immediate operation" },
        { ANVIL_ARCH_S370, ANVIL_CPU_S370_BASE, ANVIL_OP_ADD, 5, 32, false, "S/370 has no AHI" },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ANVIL_OP_ADD, 5, 32, true, "z900 has AHI" },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z900, ANVIL_OP_AND, -8, 64, false, "z900 has no RISBG mask" },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ANVIL_OP_AND, -8, 64, true, "z10 masks by RISBG" },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, ANVIL_OP_SUB, INT64_MIN, 64, false, "a subtraction of INT64_MIN is no negated AHI" },
        { ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, ANVIL_OP_MUL, 3, 64, false, "S/390 multiplies pairs by a call" },
    };
    for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(cases[k].arch, NULL);
        CHECK(cases[k].cpu == ANVIL_CPU_GENERIC || anvil_ctx_set_cpu(ctx, cases[k].cpu) == ANVIL_OK, "the CPU model is set");
        CHECK(anvil_ctx_operation_immediate(ctx, cases[k].op, cases[k].value, cases[k].bits) == cases[k].expected, cases[k].what);
        anvil_ctx_destroy(ctx);
    }
}

/* x % 8 of a signed value subtracts the biased value masked by -8: no
 * shift pair, and the form generates on every target. */
static void test_signed_power_remainder(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(arches[a], NULL);
        anvil_module_t *module = anvil_module_create(ctx, "remainder");
        anvil_type_t *types[] = { anvil_type_i32(ctx), anvil_type_i64(ctx) };
        for (size_t t = 0; t < 2; t++) {
            anvil_func_t *func = binary_func(ctx, module, t ? "wide" : "narrow", types[t]);
            anvil_value_t *eight = t ? anvil_const_i64(ctx, 8) : anvil_const_i32(ctx, 8);
            anvil_build_ret(ctx, anvil_build_smod(ctx, anvil_func_get_param(func, 0), eight, "remainder"));
            CHECK(anvil_pass_strength_reduce(func) == ANVIL_PASS_RUN_CHANGED && valid(func), "the signed remainder by 8 is reduced");
            bool masked = false;
            for (const anvil_instr_t *instr = func->blocks->first; instr; instr = instr->next)
                masked |= instr->op == ANVIL_OP_AND && instr->operands[1]->kind == ANVIL_VAL_CONST_INT &&
                          (t ? (int64_t)instr->operands[1]->data.u : (int64_t)(int32_t)instr->operands[1]->data.u) == -8;
            CHECK(masked && count_op(func, ANVIL_OP_SHL) == 0 && count_op(func, ANVIL_OP_SMOD) == 0, "x % 8 subtracts the biased value & -8");
        }
        CHECK(generate(module), "the signed remainders generate");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    test_dominated_division();
    test_implied_compares();
    test_loop_counter();
    test_operation_bounds();
    test_switch_cases();
    test_range_ends();
    test_loop_shapes();
    test_condition_shapes();
    test_nonzero_counts();
    test_guard_operands();
    test_operation_ranges();
    test_edge_shapes();
    test_prepared_extensions();
    test_guard_chains();
    test_unsigned_division();
    test_select_arm_division();
    test_infer_no_wrap();
    test_narrow_to_word();
    test_upper_halves();
    test_switch_default_from_cases();
    test_wide_shapes_converge();
    test_narrowed_constant_operand();
    test_narrow_to_word_limits();
    test_condition_folds();
    test_demanded_bits();
    test_narrow_under_trunc();
    test_mutual_facts();
    test_no_wrap_readers();
    test_boolean_truncations();
    test_constant_forms();
    test_demand_shapes();
    test_narrow_webs();
    test_web_reading_narrowed();
    test_web_exact_truncations();
    test_range_chains();
    test_outside_and_unrelated_chains();
    test_ranged_threading();
    test_allocation_failures();
    test_prepare_allocation_failures();
    test_chain_allocation_failures();
    test_chain_shapes();
    test_boolean_selects();
    test_unmerged_ranges();
    test_narrow_load_ranges();
    test_ranged_threading_shapes();
    test_loaded_extension_reuse();
    test_masked_difference();
    test_loaded_extension_signedness();
    test_slice_and_confirming_sweep();
    test_loop_entry_allocation_failures();
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        bool reduced = false;
        CHECK(loop_entry_threading(arches[a], true, &reduced) == 2 && reduced,
              "edges into a PHI-less loop header the facts decide thread with every loop keeping one entry; the other entry keeps its test");
        CHECK(loop_entry_threading(arches[a], false, &reduced) == 1 && reduced, "a PHI-less loop header's only outside edge, decided, enters the body");
        CHECK(!loop_entry_threading_phi(arches[a], true, &reduced) && reduced,
              "a decided edge into a loop header with PHIs stays where another edge from outside enters the header");
        CHECK(loop_entry_threading_phi(arches[a], false, &reduced) && reduced, "the only outside edge of a loop header with PHIs, decided, enters the body");
    }
    test_long_test_sequence();
    test_byte_products();
    test_repeated_faults();
    test_redirect_chain();
    test_operation_immediates();
    test_signed_power_remainder();
    if (failures) {
        fprintf(stderr, "%d value range regression failure(s)\n", failures);
        return 1;
    }
    printf("value range regression tests passed\n");
    return 0;
}
