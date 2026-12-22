/* uint32_t kclamp(int32_t n):
 *     x = 3; y = -7; h = 2166136261;
 *     for (i = 0; i < n; i++) { k = (i & 15) - 7; a = x + k; c = y - k;
 *         x = a < -1000 ? -1000 : a > 1000 ? 1000 : a;
 *         y = c < -1000 ? -1000 : c > 1000 ? 1000 : c;
 *         h = (h ^ (x * 5 + y * 2)) * 16777619; }
 *     return h ^ x ^ y;
 * Two clamps per iteration, as C writes them: both tests on the value,
 * then two selects. */
#include "../kit.h"

static anvil_value_t *clamp(bench_t *b, anvil_value_t *value, const char *name)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_value_t *low = anvil_const_i32(ctx, -1000), *high = anvil_const_i32(ctx, 1000);
    anvil_value_t *below = anvil_build_cmp_lt(ctx, value, low, "below"), *above = anvil_build_cmp_gt(ctx, value, high, "above");
    return anvil_build_select(ctx, below, low, anvil_build_select(ctx, above, high, value, "capped"), name);
}

bool bench_build_clamp(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { b->i32 };
    anvil_func_t *fn = bench_func(b, "kclamp", b->u32, params, 1);
    if (!fn)
        return false;
    anvil_value_t *n = bench_param(fn, 0);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "steps");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *x = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 3));
    anvil_value_t *y = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, -7));
    anvil_value_t *h = bench_loop_carry(&loop, b->u32, anvil_const_u32(ctx, 2166136261u));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *k = bench_nw(anvil_build_sub(ctx, anvil_build_and(ctx, i, anvil_const_i32(ctx, 15), "low"), anvil_const_i32(ctx, 7), "k"));
    anvil_value_t *next_x = clamp(b, bench_nw(anvil_build_add(ctx, x, k, "a")), "x1");
    anvil_value_t *next_y = clamp(b, bench_nw(anvil_build_sub(ctx, y, k, "c")), "y1");
    anvil_value_t *five = bench_nw(anvil_build_mul(ctx, next_x, anvil_const_i32(ctx, 5), "x5"));
    anvil_value_t *two = bench_nw(anvil_build_mul(ctx, next_y, anvil_const_i32(ctx, 2), "y2"));
    anvil_value_t *dot = anvil_build_bitcast(ctx, bench_nw(anvil_build_add(ctx, five, two, "dot")), b->u32, "udot");
    anvil_value_t *mixed = anvil_build_mul(ctx, anvil_build_xor(ctx, h, dot, "hx"), anvil_const_u32(ctx, 16777619u), "h1");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), next_x, next_y, mixed };
    bench_loop_close(&loop, next);
    anvil_value_t *ux = anvil_build_bitcast(ctx, x, b->u32, "ux"), *uy = anvil_build_bitcast(ctx, y, b->u32, "uy");
    return anvil_build_ret(ctx, anvil_build_xor(ctx, anvil_build_xor(ctx, h, ux, "hx"), uy, "result"));
}
