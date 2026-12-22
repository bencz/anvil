/* Lane conversions, one loop each, y[i] = convert(x[i]):
 *     void kcvt_i2f(float *y, const int32_t *x, int32_t n)     (float)x[i]
 *     void kcvt_u2f(float *y, const uint32_t *x, int32_t n)    (float)x[i]
 *     void kcvt_f2i(int32_t *y, const float *x, int32_t n)     (int32_t)x[i]
 *     void kcvt_f2d(double *y, const float *x, int32_t n)      (double)x[i]
 *     void kcvt_d2f(float *y, const double *x, int32_t n)      (float)x[i]
 *     void kcvt_i2d(double *y, const int32_t *x, int32_t n)    (double)x[i]
 *     void kcvt_d2i(int32_t *y, const double *x, int32_t n)    (int32_t)x[i]
 *     void kcvt_abs(float *y, const float *x, int32_t n)       -fabsf(x[i])
 * The same width, widening and narrowing, and the FP sign operations. */
#include "../kit.h"

typedef enum { CVT_SITOFP, CVT_UITOFP, CVT_FPTOSI, CVT_FPEXT, CVT_FPTRUNC, CVT_NEGABS } cvt_kind_t;

static anvil_value_t *convert(bench_t *b, cvt_kind_t kind, anvil_value_t *x, anvil_type_t *to)
{
    anvil_ctx_t *ctx = b->ctx;
    switch (kind) {
    case CVT_SITOFP: return anvil_build_sitofp(ctx, x, to, "y");
    case CVT_UITOFP: return anvil_build_uitofp(ctx, x, to, "y");
    case CVT_FPTOSI: return anvil_build_fptosi(ctx, x, to, "y");
    case CVT_FPEXT: return anvil_build_fpext(ctx, x, to, "y");
    case CVT_FPTRUNC: return anvil_build_fptrunc(ctx, x, to, "y");
    case CVT_NEGABS: return anvil_build_fneg(ctx, anvil_build_fabs(ctx, x, "abs"), "y");
    }
    return NULL;
}

static bool build_map(bench_t *b, const char *name, cvt_kind_t kind, anvil_type_t *from, anvil_type_t *to)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, to), anvil_type_ptr(ctx, from), b->i32 };
    anvil_func_t *fn = bench_func(b, name, NULL, params, 3);
    if (!fn)
        return false;
    anvil_func_set_fp_vectorization(fn, true);
    anvil_value_t *y = bench_param(fn, 0), *x = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *xi = anvil_build_load(ctx, from, bench_elem(b, from, x, index), "xi");
    anvil_build_store(ctx, convert(b, kind, xi, to), bench_elem(b, to, y, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

bool bench_build_convert(bench_t *b)
{
    return build_map(b, "kcvt_i2f", CVT_SITOFP, b->i32, b->f32) && build_map(b, "kcvt_u2f", CVT_UITOFP, b->u32, b->f32) &&
           build_map(b, "kcvt_f2i", CVT_FPTOSI, b->f32, b->i32) && build_map(b, "kcvt_f2d", CVT_FPEXT, b->f32, b->f64) &&
           build_map(b, "kcvt_d2f", CVT_FPTRUNC, b->f64, b->f32) && build_map(b, "kcvt_i2d", CVT_SITOFP, b->i32, b->f64) &&
           build_map(b, "kcvt_d2i", CVT_FPTOSI, b->f64, b->i32) && build_map(b, "kcvt_abs", CVT_NEGABS, b->f32, b->f32);
}
