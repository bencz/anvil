/* uint32_t kranges(const int32_t *v, size_t n):
 *     h = 0; wide = 0;
 *     for (i = 0; i < n; i++) { int x = v[i]; sign = 0; if (x < 0) { x = -x; sign = 1; }
 *         while (x >= 10) { h = h * 31 + x % 10; x /= 10; }  h = h * 31 + x + sign;
 *         u = (uint32_t)v[i];
 *         wide += ((uint64_t)u << 3) + (uint64_t)(u & 0xffff) / (uint64_t)(((u >> 16) & 0xff) + 1); }
 *     return h ^ (uint32_t)wide ^ (uint32_t)(wide >> 32);
 * Decimal digits of an absolute value, as C writes them (a signed division
 * and remainder of a value a dominating test leaves non-negative), and
 * 64-bit arithmetic on values that fit 32 bits. */
#include "../kit.h"

bool bench_build_ranges(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->uindex };
    anvil_func_t *fn = bench_func(b, "kranges", b->u32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *v = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t values;
    bench_loop_open(b, &values, fn, "values");
    anvil_value_t *i = bench_loop_carry(&values, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *h = bench_loop_carry(&values, b->u32, anvil_const_u32(ctx, 0));
    anvil_value_t *wide = bench_loop_carry(&values, u64, anvil_const_u64(ctx, 0));
    bench_loop_test(&values, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, v, i), "x");
    anvil_block_t *body = anvil_get_insert_block(ctx);
    anvil_block_t *negative = anvil_block_create(fn, "negative");
    anvil_block_t *join = anvil_block_create(fn, "join");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "is.negative"), negative, join);
    anvil_set_insert_point(ctx, negative);
    anvil_value_t *negated = bench_nw(anvil_build_sub(ctx, anvil_const_i32(ctx, 0), x, "negated"));
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *magnitude = anvil_build_phi(ctx, b->i32, "magnitude");
    anvil_phi_add_incoming(magnitude, x, body);
    anvil_phi_add_incoming(magnitude, negated, negative);
    anvil_value_t *sign = anvil_build_phi(ctx, b->u32, "sign");
    anvil_phi_add_incoming(sign, anvil_const_u32(ctx, 0), body);
    anvil_phi_add_incoming(sign, anvil_const_u32(ctx, 1), negative);

    bench_loop_t digits;
    bench_loop_open(b, &digits, fn, "digits");
    anvil_value_t *rest = bench_loop_carry(&digits, b->i32, magnitude);
    anvil_value_t *hash = bench_loop_carry(&digits, b->u32, h);
    bench_loop_test(&digits, anvil_build_cmp_ge(ctx, rest, anvil_const_i32(ctx, 10), "long"));
    anvil_value_t *digit = anvil_build_bitcast(ctx, anvil_build_smod(ctx, rest, anvil_const_i32(ctx, 10), "digit"), b->u32, "udigit");
    anvil_value_t *mixed = anvil_build_add(ctx, anvil_build_mul(ctx, hash, anvil_const_u32(ctx, 31), "h31"), digit, "h1");
    anvil_value_t *next_digits[] = { anvil_build_sdiv(ctx, rest, anvil_const_i32(ctx, 10), "shorter"), mixed };
    bench_loop_close(&digits, next_digits);

    anvil_value_t *last = anvil_build_bitcast(ctx, rest, b->u32, "ulast");
    anvil_value_t *hashed = anvil_build_add(ctx, anvil_build_add(ctx, anvil_build_mul(ctx, hash, anvil_const_u32(ctx, 31), "e31"), last, "e1"), sign, "e2");
    anvil_value_t *u = anvil_build_bitcast(ctx, x, b->u32, "u");
    anvil_value_t *scaled = anvil_build_shl(ctx, anvil_build_zext(ctx, u, u64, "u64"), anvil_const_u64(ctx, 3), "scaled");
    anvil_value_t *low = anvil_build_zext(ctx, anvil_build_and(ctx, u, anvil_const_u32(ctx, 0xffff), "low"), u64, "low64");
    anvil_value_t *byte = anvil_build_and(ctx, anvil_build_shr(ctx, u, anvil_const_u32(ctx, 16), "high"), anvil_const_u32(ctx, 0xff), "byte");
    anvil_value_t *divisor = anvil_build_zext(ctx, anvil_build_add(ctx, byte, anvil_const_u32(ctx, 1), "byte1"), u64, "divisor");
    anvil_value_t *quotient = anvil_build_udiv(ctx, low, divisor, "quotient");
    anvil_value_t *grown = anvil_build_add(ctx, wide, anvil_build_add(ctx, scaled, quotient, "term"), "wide1");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), hashed, grown };
    bench_loop_close(&values, next);
    anvil_value_t *bottom = anvil_build_trunc(ctx, wide, b->u32, "bottom");
    anvil_value_t *top = anvil_build_trunc(ctx, anvil_build_shr(ctx, wide, anvil_const_u64(ctx, 32), "upper"), b->u32, "top");
    return anvil_build_ret(ctx, anvil_build_xor(ctx, anvil_build_xor(ctx, h, bottom, "hb"), top, "result"));
}
