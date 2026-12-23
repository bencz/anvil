/* double kfpselect(const double *v, const double *w, int32_t n):
 *     double up = 0, low = 0, picked = 0;
 *     for (i = 0; i < n; i++) {
 *         double x = v[i], y = w[i];
 *         up += x > 0.0 ? x : 0.0;
 *         low += x < y ? x : y;
 *         picked += x > y ? y : 0.25;
 *     }
 *     return up + low * 0.5 + picked * 0.25;
 * FP selects of the compare before them: a bound by zero, a minimum of
 * two variables and a choice between other values.  Every value is a
 * short binary fraction, so each sum is exact. */
#include "../kit.h"

bool bench_build_fpselect(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pf64 = anvil_type_ptr(ctx, b->f64);
    anvil_type_t *params[] = { pf64, pf64, b->i32 };
    anvil_func_t *fn = bench_func(b, "kfpselect", b->f64, params, 3);
    if (!fn)
        return false;
    anvil_value_t *v = bench_param(fn, 0), *w = bench_param(fn, 1), *n = bench_param(fn, 2);
    anvil_value_t *zero = anvil_const_f64(ctx, 0.0);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *up = bench_loop_carry(&loop, b->f64, zero);
    anvil_value_t *low = bench_loop_carry(&loop, b->f64, zero);
    anvil_value_t *picked = bench_loop_carry(&loop, b->f64, zero);
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *x = anvil_build_load(ctx, b->f64, bench_elem(b, b->f64, v, index), "x");
    anvil_value_t *y = anvil_build_load(ctx, b->f64, bench_elem(b, b->f64, w, index), "y");
    anvil_value_t *positive = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, zero, "above"), x, zero, "positive");
    anvil_value_t *least = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, x, y, "below"), x, y, "least");
    anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, y, "over"), y, anvil_const_f64(ctx, 0.25), "chosen");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), anvil_build_fadd(ctx, up, positive, "up1"),
                              anvil_build_fadd(ctx, low, least, "low1"), anvil_build_fadd(ctx, picked, chosen, "picked1") };
    bench_loop_close(&loop, next);
    anvil_value_t *half = anvil_build_fmul(ctx, low, anvil_const_f64(ctx, 0.5), "half");
    anvil_value_t *quarter = anvil_build_fmul(ctx, picked, anvil_const_f64(ctx, 0.25), "quarter");
    return anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_build_fadd(ctx, up, half, "partial"), quarter, "result"));
}
