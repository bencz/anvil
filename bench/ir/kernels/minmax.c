/* Minimum and maximum written as a compare and a select:
 *     void kmin_s32(int32_t *y, const int32_t *a, const int32_t *b, int32_t n)   y[i] = a[i] < b[i] ? a[i] : b[i]
 *     void kmax_u8(uint8_t *y, const uint8_t *a, const uint8_t *b, int32_t n)    y[i] = a[i] > b[i] ? a[i] : b[i]
 *     void kclamp_s16(int16_t *y, const int16_t *x, int16_t lo, int16_t hi, int32_t n)
 *         y[i] = x[i] < lo ? lo : x[i] > hi ? hi : x[i]
 *     uint32_t kmin_chain(uint32_t x, uint32_t bound, int32_t n)
 *         for (i = 0; i < n; i++) x = min(x * 5 + 7, bound) ^ i; return x;  (a scalar recurrence) */
#include "../kit.h"

typedef enum { PICK_MIN_SIGNED, PICK_MAX_UNSIGNED } pick_t;

static bool build_pick(bench_t *b, const char *name, anvil_type_t *element, pick_t pick)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *params[] = { pointer, pointer, pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, name, NULL, params, 4);
    if (!fn)
        return false;
    anvil_value_t *y = bench_param(fn, 0), *pa = bench_param(fn, 1), *pb = bench_param(fn, 2), *n = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *ai = anvil_build_load(ctx, element, bench_elem(b, element, pa, index), "ai");
    anvil_value_t *bi = anvil_build_load(ctx, element, bench_elem(b, element, pb, index), "bi");
    anvil_value_t *test = pick == PICK_MIN_SIGNED ? anvil_build_cmp_lt(ctx, ai, bi, "less") : anvil_build_cmp_ugt(ctx, ai, bi, "greater");
    anvil_build_store(ctx, anvil_build_select(ctx, test, ai, bi, "picked"), bench_elem(b, element, y, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

static bool build_clamp(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, b->i16);
    anvil_type_t *params[] = { pointer, pointer, b->i16, b->i16, b->i32 };
    anvil_func_t *fn = bench_func(b, "kclamp_s16", NULL, params, 5);
    if (!fn)
        return false;
    anvil_value_t *y = bench_param(fn, 0), *x = bench_param(fn, 1), *lo = bench_param(fn, 2), *hi = bench_param(fn, 3);
    anvil_value_t *n = bench_param(fn, 4);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *xi = anvil_build_load(ctx, b->i16, bench_elem(b, b->i16, x, index), "xi");
    anvil_value_t *capped = anvil_build_select(ctx, anvil_build_cmp_gt(ctx, xi, hi, "above"), hi, xi, "capped");
    anvil_value_t *clamped = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, xi, lo, "below"), lo, capped, "clamped");
    anvil_build_store(ctx, clamped, bench_elem(b, b->i16, y, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

static bool build_chain(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { b->u32, b->u32, b->i32 };
    anvil_func_t *fn = bench_func(b, "kmin_chain", b->u32, params, 3);
    if (!fn)
        return false;
    anvil_value_t *start = bench_param(fn, 0), *bound = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "steps");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *x = bench_loop_carry(&loop, b->u32, start);
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *step = anvil_build_add(ctx, anvil_build_mul(ctx, x, anvil_const_u32(ctx, 5), "x5"), anvil_const_u32(ctx, 7), "step");
    anvil_value_t *low = anvil_build_select(ctx, anvil_build_cmp_ult(ctx, step, bound, "below"), step, bound, "low");
    anvil_value_t *mixed = anvil_build_xor(ctx, low, anvil_build_bitcast(ctx, i, b->u32, "ui"), "mixed");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), mixed };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, x);
}

bool bench_build_minmax(bench_t *b)
{
    return build_pick(b, "kmin_s32", b->i32, PICK_MIN_SIGNED) && build_pick(b, "kmax_u8", b->u8, PICK_MAX_UNSIGNED) && build_clamp(b) &&
           build_chain(b);
}
