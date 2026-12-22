/* Interleaved access, two fields per element:
 *     void kdeinterleave(int32_t *y, const int32_t *x, int32_t n)     y[i] = x[2i] - x[2i + 1]
 *     void kinterleave(int32_t *y, const int32_t *a, const int32_t *b, int32_t n)
 *         y[2i] = a[i] + b[i]; y[2i + 1] = a[i] - b[i]
 *     void kcmul(float *y, const float *a, const float *b, int32_t n)  complex products of (re, im) pairs */
#include "../kit.h"

static anvil_value_t *pair_index(bench_t *b, anvil_value_t *i, int32_t field)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_value_t *twice = bench_nw(anvil_build_mul(ctx, i, anvil_const_i32(ctx, 2), "twice"));
    anvil_value_t *at = field ? bench_nw(anvil_build_add(ctx, twice, anvil_const_i32(ctx, field), "odd")) : twice;
    return bench_to_index(b, at, b->index, true);
}

static bool build_deinterleave(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, b->i32);
    anvil_type_t *params[] = { pointer, pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, "kdeinterleave", NULL, params, 3);
    if (!fn)
        return false;
    anvil_value_t *y = bench_param(fn, 0), *x = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *even = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, x, pair_index(b, i, 0)), "even");
    anvil_value_t *odd = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, x, pair_index(b, i, 1)), "odd");
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_build_store(ctx, anvil_build_sub(ctx, even, odd, "difference"), bench_elem(b, b->i32, y, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

static bool build_interleave(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, b->i32);
    anvil_type_t *params[] = { pointer, pointer, pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, "kinterleave", NULL, params, 4);
    if (!fn)
        return false;
    anvil_value_t *y = bench_param(fn, 0), *pa = bench_param(fn, 1), *pb = bench_param(fn, 2), *n = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *ai = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, pa, index), "ai");
    anvil_value_t *bi = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, pb, index), "bi");
    anvil_build_store(ctx, anvil_build_add(ctx, ai, bi, "sum"), bench_elem(b, b->i32, y, pair_index(b, i, 0)));
    anvil_build_store(ctx, anvil_build_sub(ctx, ai, bi, "difference"), bench_elem(b, b->i32, y, pair_index(b, i, 1)));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

static bool build_cmul(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, b->f32);
    anvil_type_t *params[] = { pointer, pointer, pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, "kcmul", NULL, params, 4);
    if (!fn)
        return false;
    anvil_func_set_fp_vectorization(fn, true);
    anvil_value_t *y = bench_param(fn, 0), *pa = bench_param(fn, 1), *pb = bench_param(fn, 2), *n = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *re = pair_index(b, i, 0), *im = pair_index(b, i, 1);
    anvil_value_t *ar = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, pa, re), "ar");
    anvil_value_t *ai = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, pa, im), "ai");
    anvil_value_t *br = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, pb, re), "br");
    anvil_value_t *bi = anvil_build_load(ctx, b->f32, bench_elem(b, b->f32, pb, im), "bi");
    anvil_value_t *real = anvil_build_fsub(ctx, anvil_build_fmul(ctx, ar, br, "rr"), anvil_build_fmul(ctx, ai, bi, "ii"), "real");
    anvil_value_t *imag = anvil_build_fadd(ctx, anvil_build_fmul(ctx, ar, bi, "ri"), anvil_build_fmul(ctx, ai, br, "ir"), "imag");
    anvil_build_store(ctx, real, bench_elem(b, b->f32, y, re));
    anvil_build_store(ctx, imag, bench_elem(b, b->f32, y, im));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

bool bench_build_stride2(bench_t *b)
{
    return build_deinterleave(b) && build_interleave(b) && build_cmul(b);
}
