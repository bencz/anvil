/* uint64_t kpack(const uint32_t *p, size_t n):
 *     h = 0; for (i = 0; i + 2 <= n; i += 2) {
 *     uint64_t pair = (uint64_t)p[i + 1] << 32 | p[i];
 *     uint64_t field = (pair & ~0xff0) | (((uint64_t)p[i + 1] << 4) & 0xff0);
 *     h = h * 31 + (pair ^ (field << 1)); }  return h;
 * Two words packed into 64 bits (the high one shifted, the low one zero
 * extended) and a field inserted under a mask. */
#include "../kit.h"

bool bench_build_pack(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->u32), b->uindex };
    anvil_func_t *fn = bench_func(b, "kpack", u64, params, 2);
    if (!fn)
        return false;
    anvil_value_t *p = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "pairs");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *h = bench_loop_carry(&loop, u64, anvil_const_u64(ctx, 0));
    anvil_value_t *end = anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 2), "end");
    bench_loop_test(&loop, anvil_build_cmp_ule(ctx, end, n, "more"));
    anvil_value_t *next_index = anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "next");
    anvil_value_t *low = anvil_build_load(ctx, b->u32, bench_elem(b, b->u32, p, i), "low");
    anvil_value_t *high = anvil_build_load(ctx, b->u32, bench_elem(b, b->u32, p, next_index), "high");
    anvil_value_t *high64 = anvil_build_zext(ctx, high, u64, "high64");
    anvil_value_t *pair = anvil_build_or(ctx, anvil_build_shl(ctx, high64, anvil_const_u64(ctx, 32), "upper"), anvil_build_zext(ctx, low, u64, "low64"), "pair");
    anvil_value_t *kept = anvil_build_and(ctx, pair, anvil_const_u64(ctx, ~UINT64_C(0xff0)), "kept");
    anvil_value_t *bits = anvil_build_and(ctx, anvil_build_shl(ctx, high64, anvil_const_u64(ctx, 4), "placed"), anvil_const_u64(ctx, 0xff0), "bits");
    anvil_value_t *field = anvil_build_or(ctx, kept, bits, "field");
    anvil_value_t *mixed = anvil_build_xor(ctx, pair, anvil_build_shl(ctx, field, anvil_const_u64(ctx, 1), "moved"), "mixed");
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_mul(ctx, h, anvil_const_u64(ctx, 31), "hashed"), mixed, "sum");
    anvil_value_t *next[] = { end, sum };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, h);
}
