/* int32_t kfpmix(double *dst, const int32_t *src, int32_t n):
 *     for (i = 0; i < n; i++) {
 *         double x = (double)src[i] * 0.1;
 *         double y = x > 2.5 ? x : 2.5;
 *         dst[i] = x >= 0.0 ? y : 0.25;
 *         total += (int32_t)y + src[i] % 7;
 *     }
 * Moves between integer and FP registers (both conversions), FP constants,
 * FP selects (one against zero) and a remainder, per element. */
#include "../kit.h"

bool bench_build_fpmix(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->f64), anvil_type_ptr(ctx, b->i32), b->i32 };
    anvil_func_t *fn = bench_func(b, "kfpmix", b->i32, params, 3);
    if (!fn)
        return false;
    anvil_value_t *dst = bench_param(fn, 0), *src = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *total = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *v = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, src, index), "v");
    anvil_value_t *x = anvil_build_fmul(ctx, anvil_build_sitofp(ctx, v, b->f64, "wide"), anvil_const_f64(ctx, 0.1), "x");
    anvil_value_t *limit = anvil_const_f64(ctx, 2.5);
    anvil_value_t *y = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, limit, "above"), x, limit, "y");
    anvil_value_t *nonnegative = anvil_build_fcmp(ctx, ANVIL_FCMP_OGE, x, anvil_const_f64(ctx, 0.0), "nonnegative");
    anvil_build_store(ctx, anvil_build_select(ctx, nonnegative, y, anvil_const_f64(ctx, 0.25), "kept"), bench_elem(b, b->f64, dst, index));
    anvil_value_t *whole = anvil_build_fptosi(ctx, y, b->i32, "whole");
    anvil_value_t *rest = anvil_build_smod(ctx, v, anvil_const_i32(ctx, 7), "rest");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")),
                              bench_nw(anvil_build_add(ctx, total, bench_nw(anvil_build_add(ctx, whole, rest, "step")), "total1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, total);
}
