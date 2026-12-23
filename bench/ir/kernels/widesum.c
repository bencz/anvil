/* int64_t kwidesum(const int32_t *a, size_t n):
 *     int64_t sum = 0;
 *     for (i = 0; i < n; i++) sum += a[i];
 *     return sum;
 * C's sum of int elements into a long: each element sign-extended, the
 * vector loop accumulating them into 64-bit lanes. */
#include "../kit.h"

bool bench_build_widesum(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->uindex };
    anvil_func_t *fn = bench_func(b, "kwidesum", b->i64, params, 2);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, i), "x");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"),
                              bench_nw(anvil_build_add(ctx, sum, anvil_build_sext(ctx, x, b->i64, "wide"), "sum1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, sum);
}
