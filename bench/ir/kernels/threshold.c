/* int64_t kthreshold(const double *a, size_t n, double lo, double hi, double *out):
 *     int64_t above = 0; double sum = 0;
 *     for (i = 0; i < n; i++) {
 *         double x = a[i];
 *         if (x != x) continue;
 *         above += x > hi;
 *         sum += x > hi ? hi : x < lo ? lo : x;
 *     }
 *     *out = sum; return above;
 * Floating-point compares as a branch (unordered), a 0/1 value and selects,
 * one compare read twice; the sum in order keeps both compilers scalar. */
#include "../kit.h"

bool bench_build_threshold(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *f64_ptr = anvil_type_ptr(ctx, b->f64);
    anvil_type_t *params[] = { f64_ptr, b->uindex, b->f64, b->f64, f64_ptr };
    anvil_func_t *fn = bench_func(b, "kthreshold", b->i64, params, 5);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1), *lo = bench_param(fn, 2), *hi = bench_param(fn, 3), *out = bench_param(fn, 4);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *above = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, b->f64, anvil_const_f64(ctx, 0.0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, b->f64, bench_elem(b, b->f64, a, i), "x");
    anvil_block_t *body = loop.body;
    anvil_block_t *work = anvil_block_create(fn, "work"), *join = anvil_block_create(fn, "join");
    anvil_build_br_cond(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_UNO, x, x, "nan"), join, work);
    anvil_set_insert_point(ctx, work);
    anvil_value_t *high = anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, hi, "high");
    anvil_value_t *counted = bench_nw(anvil_build_add(ctx, above, anvil_build_zext(ctx, high, b->i64, "one"), "above1"));
    anvil_value_t *low = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, x, lo, "low"), lo, x, "floor");
    anvil_value_t *added = anvil_build_fadd(ctx, sum, anvil_build_select(ctx, high, hi, low, "clamped"), "sum1");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *above_next = anvil_build_phi(ctx, b->i64, "above2");
    anvil_phi_add_incoming(above_next, above, body);
    anvil_phi_add_incoming(above_next, counted, work);
    anvil_value_t *sum_next = anvil_build_phi(ctx, b->f64, "sum2");
    anvil_phi_add_incoming(sum_next, sum, body);
    anvil_phi_add_incoming(sum_next, added, work);
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), above_next, sum_next };
    bench_loop_close(&loop, next);
    return anvil_build_store(ctx, sum, out) && anvil_build_ret(ctx, above);
}
