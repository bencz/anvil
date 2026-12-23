/* uint64_t kbitfield(const int32_t *a, size_t n, uint32_t *packed):
 *     h = 0; for (i = 0; i < n; i++) { int32_t x = a[i]; uint32_t w = packed[i];
 *     w = (w & ~0x3ff0u) | (((uint32_t)x << 4) & 0x3ff0u);
 *     w = (w & ~(uint32_t)x) | ((uint32_t)i & 0xf000000fu); packed[i] = w;
 *     int32_t m = x < 0 ? -x : x;
 *     h += (uint64_t)((int64_t)m * x) ^ ((uint64_t)w << 3); }  return h;
 * Bit manipulation: a field inserted under a mask, a complemented operand,
 * a mask whose ones wrap around, an absolute value, a product of two
 * sign-extended words and a zero extension shifted left. */
#include "../kit.h"

bool bench_build_bitfield(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->uindex, anvil_type_ptr(ctx, b->u32) };
    anvil_func_t *fn = bench_func(b, "kbitfield", u64, params, 3);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1), *packed = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "items");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *h = bench_loop_carry(&loop, u64, anvil_const_u64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, i), "x");
    anvil_value_t *slot = bench_elem(b, b->u32, packed, i);
    anvil_value_t *w = anvil_build_load(ctx, b->u32, slot, "w");
    anvil_value_t *bits = anvil_build_bitcast(ctx, x, b->u32, "bits");
    anvil_value_t *kept = anvil_build_and(ctx, w, anvil_const_u32(ctx, ~0x3ff0u), "kept");
    anvil_value_t *field = anvil_build_and(ctx, anvil_build_shl(ctx, bits, anvil_const_u32(ctx, 4), "shifted"), anvil_const_u32(ctx, 0x3ff0u), "field");
    anvil_value_t *inserted = anvil_build_or(ctx, kept, field, "inserted");
    anvil_value_t *cleared = anvil_build_and(ctx, inserted, anvil_build_not(ctx, bits, "inverse"), "cleared");
    anvil_value_t *count = anvil_type_size(b->uindex) > 4 ? anvil_build_trunc(ctx, i, b->u32, "count") : anvil_build_bitcast(ctx, i, b->u32, "count");
    anvil_value_t *ends = anvil_build_and(ctx, count, anvil_const_u32(ctx, 0xf000000fu), "ends");
    anvil_value_t *word = anvil_build_or(ctx, cleared, ends, "word");
    anvil_build_store(ctx, word, slot);
    anvil_value_t *negative = anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "negative");
    anvil_value_t *magnitude = anvil_build_select(ctx, negative, anvil_build_neg(ctx, x, "minus"), x, "magnitude");
    anvil_value_t *product = bench_nw(anvil_build_mul(ctx, anvil_build_sext(ctx, magnitude, b->i64, "wide_m"), anvil_build_sext(ctx, x, b->i64, "wide_x"),
                                                      "product"));
    anvil_value_t *scaled = anvil_build_shl(ctx, anvil_build_zext(ctx, word, u64, "wide_w"), anvil_const_u64(ctx, 3), "scaled");
    anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_bitcast(ctx, product, u64, "product_bits"), scaled, "mixed");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), anvil_build_add(ctx, h, mixed, "h1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, h);
}
