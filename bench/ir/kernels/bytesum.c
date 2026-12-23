/* uint32_t kbytesum(const uint8_t *a, size_t n):
 *     uint16_t up = 0, down = 0;
 *     for (i = 0; i < n; i++) up += a[i];
 *     for (i = 0; i < n; i++) down += (int8_t)a[i];
 *     return (uint32_t)up << 16 | down;
 * Bytes summed into 16-bit accumulators (wrapping), zero- and then
 * sign-extended: the vector loops accumulate them into halfword lanes. */
#include "../kit.h"

static anvil_value_t *byte_sum(bench_t *b, anvil_func_t *fn, anvil_value_t *a, anvil_value_t *n, bool sign)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *halfword = sign ? anvil_type_i16(ctx) : anvil_type_u16(ctx), *byte = sign ? b->i8 : b->u8;
    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, sign ? "down" : "up");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, halfword, sign ? anvil_const_i16(ctx, 0) : anvil_const_u16(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, byte, bench_elem(b, byte, a, i), "x");
    anvil_value_t *wide = sign ? anvil_build_sext(ctx, x, halfword, "wide") : anvil_build_zext(ctx, x, halfword, "wide");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), anvil_build_add(ctx, sum, wide, "sum1") };
    bench_loop_close(&loop, next);
    return sum;
}

bool bench_build_bytesum(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->u8), b->uindex };
    anvil_func_t *fn = bench_func(b, "kbytesum", b->u32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1);
    anvil_value_t *up = byte_sum(b, fn, a, n, false);
    anvil_value_t *down = byte_sum(b, fn, anvil_build_bitcast(ctx, a, anvil_type_ptr(ctx, b->i8), "signed_bytes"), n, true);
    anvil_value_t *high = anvil_build_shl(ctx, anvil_build_zext(ctx, up, b->u32, "up32"), anvil_const_u32(ctx, 16), "high");
    return anvil_build_ret(ctx, anvil_build_or(ctx, high, anvil_build_zext(ctx, down, b->u32, "down32"), "both"));
}
