/* uint32_t kdecimal(uint8_t *total, const uint8_t *amounts, size_t n, const uint8_t *limit):
 *     count = 0; for (i = 0; i < n; i++) { count += total(15,2) = total + amounts[i](9,2) overflows;
 *     count += amounts[i] > limit(9,2); }  return count;
 * Decimal arithmetic on packed decimals in storage (anvil_build_decimal_add, _compare): the run-time routines, or
 * the CPU's decimal instructions (POWER8 and later). */
#include "../kit.h"

enum { AMOUNT_BYTES = 5 };

bool bench_build_decimal(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pbyte = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *params[] = { pbyte, pbyte, b->uindex, pbyte };
    anvil_func_t *fn = bench_func(b, "kdecimal", b->u32, params, 4);
    if (!fn)
        return false;
    anvil_value_t *total = bench_param(fn, 0), *amounts = bench_param(fn, 1), *n = bench_param(fn, 2), *limit = bench_param(fn, 3);
    anvil_type_t *sum = anvil_type_decimal_packed(ctx, 15, 2);
    anvil_type_t *amount = anvil_type_decimal_packed(ctx, 9, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "amounts");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *count = bench_loop_carry(&loop, b->u32, anvil_const_u32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *at = bench_nw(anvil_build_mul(ctx, i, bench_index_const(b, b->uindex, AMOUNT_BYTES), "at"));
    anvil_value_t *item = bench_elem(b, b->u8, amounts, at);
    anvil_value_t *overflow = anvil_build_decimal_add(ctx, total, sum, total, sum, item, amount, "overflow");
    anvil_value_t *order = anvil_build_decimal_compare(ctx, item, amount, limit, amount, "order");
    anvil_value_t *lost = anvil_build_zext(ctx, anvil_build_cmp_ne(ctx, overflow, anvil_const_i32(ctx, 0), "lost"), b->u32, "lost32");
    anvil_value_t *above = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, order, anvil_const_i32(ctx, 0), "above"), b->u32, "above32");
    anvil_value_t *counted = anvil_build_add(ctx, anvil_build_add(ctx, count, lost, "c1"), above, "c2");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), counted };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, count);
}
