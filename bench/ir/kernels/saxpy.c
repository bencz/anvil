/* void ksaxpy(float *y, const float *x, float a, int32_t n):
 *     for (i = 0; i < n; i++) y[i] = a * x[i] + y[i];
 * float ksdot(const float *x, const float *y, int32_t n):
 *     float s = 0; for (i = 0; i < n; i++) s += x[i] * y[i]; return s;
 * Single-precision lanes; the sum keeps C's order (no reassociation). */
#include "../kit.h"

static bool build_saxpy(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pf32 = anvil_type_ptr(ctx, b->f32);
    anvil_type_t *params[] = { pf32, pf32, b->f32, b->i32 };
    anvil_func_t *fn = bench_func(b, "ksaxpy", NULL, params, 4);
    if (!fn)
        return false;
    /* C's defaults under the reference compiler: lane-wise FP is allowed
     * and a*x + y within one expression may fuse (-ffp-contract=on). */
    anvil_func_set_fp_vectorization(fn, true);
    anvil_func_set_fp_contraction(fn, true);
    anvil_value_t *y = bench_param(fn, 0), *x = bench_param(fn, 1), *a = bench_param(fn, 2), *n = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *xi = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, x, index), "xi");
    anvil_value_t *yp = bench_elem(b, b->f32, y, index);
    anvil_value_t *yi = anvil_build_load(ctx, b->f32, yp, "yi");
    anvil_build_store(ctx, anvil_build_fadd(ctx, anvil_build_fmul(ctx, a, xi, "ax"), yi, "sum"), yp);
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

static bool build_sdot(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pf32 = anvil_type_ptr(ctx, b->f32);
    anvil_type_t *params[] = { pf32, pf32, b->i32 };
    anvil_func_t *fn = bench_func(b, "ksdot", b->f32, params, 3);
    if (!fn)
        return false;
    anvil_func_set_fp_vectorization(fn, true);
    anvil_func_set_fp_contraction(fn, true);
    anvil_value_t *x = bench_param(fn, 0), *y = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *s = bench_loop_carry(&loop, b->f32, anvil_const_f32(ctx, 0.0f));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *xi = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, x, index), "xi");
    anvil_value_t *yi = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, y, index), "yi");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")),
                              anvil_build_fadd(ctx, s, anvil_build_fmul(ctx, xi, yi, "prod"), "s1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, s);
}

bool bench_build_saxpy(bench_t *b)
{
    return build_saxpy(b) && build_sdot(b);
}
