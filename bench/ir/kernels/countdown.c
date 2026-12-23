/* uint32_t kcountdown(const uint8_t *p, int32_t n):
 *     h = 5381; for (i = n - 1; i >= 0; i--) h = (h * 33) ^ (p[i] + i);
 * A loop counting down that reads its counter as a value (it does not
 * count to zero over addresses), run over 1 to 64 bytes: runtime unrolling
 * of the i >= 0 test, its trip test sending the short runs straight to the
 * remainder. */
#include "../kit.h"

bool bench_build_countdown(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pu8 = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *params[] = { pu8, b->i32 };
    anvil_func_t *fn = bench_func(b, "kcountdown", b->u32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *p = bench_param(fn, 0), *n = bench_param(fn, 1);
    anvil_value_t *last = bench_nw(anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "last"));

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "bytes");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, last);
    anvil_value_t *h = bench_loop_carry(&loop, b->u32, anvil_const_u32(ctx, 5381));
    bench_loop_test(&loop, anvil_build_cmp_ge(ctx, i, anvil_const_i32(ctx, 0), "more"));
    anvil_value_t *byte = anvil_build_load(ctx, b->u8, bench_elem(b, b->u8, p, bench_to_index(b, i, b->index, true)), "byte");
    anvil_value_t *mixed = anvil_build_add(ctx, anvil_build_zext(ctx, byte, b->u32, "wide"), anvil_build_bitcast(ctx, i, b->u32, "bits"), "mixed");
    anvil_value_t *next[] = { bench_nw(anvil_build_sub(ctx, i, anvil_const_i32(ctx, 1), "i1")),
                              anvil_build_xor(ctx, anvil_build_mul(ctx, h, anvil_const_u32(ctx, 33), "scaled"), mixed, "h1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, h);
}
