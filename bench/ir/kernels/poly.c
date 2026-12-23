/* double kpoly(const double *c, size_t n, double x):
 *     double r = 0;
 *     for (i = 0; i < n; i++) r = r * x + c[i];
 *     return r;
 * Horner's rule: a chain of multiply-adds, each waiting for the last, which
 * contract into fused ones where the target has them (C's
 * -ffp-contract=on). */
#include "../kit.h"

bool bench_build_poly(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->f64), b->uindex, b->f64 };
    anvil_func_t *fn = bench_func(b, "kpoly", b->f64, params, 3);
    if (!fn)
        return false;
    anvil_func_set_fp_contraction(fn, true);
    anvil_value_t *c = bench_param(fn, 0), *n = bench_param(fn, 1), *x = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "terms");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *r = bench_loop_carry(&loop, b->f64, anvil_const_f64(ctx, 0.0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *term = anvil_build_load(ctx, b->f64, bench_elem(b, b->f64, c, i), "term");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"),
                              anvil_build_fadd(ctx, anvil_build_fmul(ctx, r, x, "scaled"), term, "r1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, r);
}
