/* uint64_t kedges(const uint64_t *values, uint64_t *out, size_t n):
 *     uint64_t h = 0;
 *     for (i = 0; i < n; i++) {
 *         uint64_t v = values[i];
 *         for each width W of 8, 16, 32, 64:
 *             h = mix(h, ctpop((uW)v)); h = mix(h, ctlz((uW)v)); h = mix(h, cttz((uW)v));
 *         h = mix(h, bswap((u16)v)); h = mix(h, bswap((u32)v)); h = mix(h, bswap(v));
 *         h = mix(h, (int64_t)bswap((int32_t)v)); h = mix(h, (int64_t)bswap((int16_t)v));
 *         h = mix(h, bswap(((u32 *)values)[2 * i]));
 *         h = mix(h, bswap(values[i]));
 *         h = mix(h, (int64_t)bswap(((int32_t *)values)[2 * i + 1]));
 *         out[i] = bswap(v);
 *         ((u32 *)(out + n))[i] = bswap((u32)v);
 *         h = mix(h, trips of c &= c - 1 from (u32)v);   and from v
 *         h = mix(h, trips of c >>= 1 from (u32)v);      and from v
 *         h = mix(h, trips of c <<= 1 from v);
 *     }
 *     return h;
 * with mix(h, x) = (h ^ x) * 0x100000001b3: every count at every width,
 * the narrow and signed byte swaps, byte-reversed loads and stores, and the
 * bit-counting loops the optimizer puts in closed form, on edge values. */
#include "../kit.h"

static anvil_value_t *mix(bench_t *b, anvil_value_t *h, anvil_value_t *x)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *type = anvil_value_get_type(x);
    if (type != u64)
        x = anvil_type_is_signed(type) ? anvil_build_sext(ctx, x, u64, "wide") : anvil_build_zext(ctx, x, u64, "wide");
    return anvil_build_mul(ctx, anvil_build_xor(ctx, h, x, "mixed"), anvil_const_u64(ctx, UINT64_C(0x100000001b3)), "h");
}

/* How many times `step` (AND: c &= c - 1, SHR: c >>= 1, SHL: c <<= 1)
 * runs before c, starting at `start`, is zero. */
static anvil_value_t *trips(bench_t *b, anvil_func_t *fn, anvil_value_t *start, anvil_op_t step, const char *name)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *type = anvil_value_get_type(start), *u64 = anvil_type_u64(ctx);
    anvil_value_t *zero = type == u64 ? anvil_const_u64(ctx, 0) : anvil_const_u32(ctx, 0);
    anvil_value_t *one = type == u64 ? anvil_const_u64(ctx, 1) : anvil_const_u32(ctx, 1);
    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, name);
    anvil_value_t *c = bench_loop_carry(&loop, type, start);
    anvil_value_t *count = bench_loop_carry(&loop, u64, anvil_const_u64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ne(ctx, c, zero, "more"));
    anvil_value_t *next[2];
    if (step == ANVIL_OP_AND)
        next[0] = anvil_build_and(ctx, c, anvil_build_sub(ctx, c, one, "below"), "cleared");
    else if (step == ANVIL_OP_SHR)
        next[0] = anvil_build_shr(ctx, c, one, "halved");
    else
        next[0] = anvil_build_shl(ctx, c, one, "doubled");
    next[1] = anvil_build_add(ctx, count, anvil_const_u64(ctx, 1), "counted");
    bench_loop_close(&loop, next);
    return count;
}

bool bench_build_edges(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u16 = anvil_type_u16(ctx), *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
    anvil_type_t *i16 = anvil_type_i16(ctx), *i32 = anvil_type_i32(ctx), *u8 = anvil_type_u8(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, u64), anvil_type_ptr(ctx, u64), b->uindex };
    anvil_func_t *fn = bench_func(b, "kedges", u64, params, 3);
    if (!fn)
        return false;
    anvil_value_t *values = bench_param(fn, 0), *out = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t outer;
    bench_loop_open(b, &outer, fn, "values");
    anvil_value_t *i = bench_loop_carry(&outer, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *hash = bench_loop_carry(&outer, u64, anvil_const_u64(ctx, 0)), *h = hash;
    bench_loop_test(&outer, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *v = anvil_build_load(ctx, u64, bench_elem(b, u64, values, i), "v");
    anvil_type_t *widths[] = { u8, u16, u32, u64 };
    for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w++) {
        anvil_value_t *t = widths[w] == u64 ? v : anvil_build_trunc(ctx, v, widths[w], "narrow");
        h = mix(b, h, anvil_build_ctpop(ctx, t, "population"));
        h = mix(b, h, anvil_build_ctlz(ctx, t, "leading"));
        h = mix(b, h, anvil_build_cttz(ctx, t, "trailing"));
    }
    anvil_value_t *v32 = anvil_build_trunc(ctx, v, u32, "v32");
    h = mix(b, h, anvil_build_bswap(ctx, anvil_build_trunc(ctx, v, u16, "v16"), "swap16"));
    h = mix(b, h, anvil_build_bswap(ctx, v32, "swap32"));
    h = mix(b, h, anvil_build_bswap(ctx, v, "swap64"));
    h = mix(b, h, anvil_build_bswap(ctx, anvil_build_trunc(ctx, v, i32, "s32"), "signed32"));
    h = mix(b, h, anvil_build_bswap(ctx, anvil_build_trunc(ctx, v, i16, "s16"), "signed16"));

    anvil_value_t *two = bench_index_const(b, b->uindex, 2), *first = anvil_build_mul(ctx, i, two, "first");
    anvil_value_t *second = anvil_build_add(ctx, first, bench_index_const(b, b->uindex, 1), "second");
    anvil_value_t *halves = anvil_build_bitcast(ctx, values, anvil_type_ptr(ctx, u32), "halves");
    anvil_value_t *signed_halves = anvil_build_bitcast(ctx, values, anvil_type_ptr(ctx, i32), "signed_halves");
    h = mix(b, h, anvil_build_bswap(ctx, anvil_build_load(ctx, u32, bench_elem(b, u32, halves, first), "word"), "loaded32"));
    h = mix(b, h, anvil_build_bswap(ctx, anvil_build_load(ctx, u64, bench_elem(b, u64, values, i), "doubleword"), "loaded64"));
    h = mix(b, h, anvil_build_bswap(ctx, anvil_build_load(ctx, i32, bench_elem(b, i32, signed_halves, second), "signed"), "loadeds"));
    anvil_build_store(ctx, anvil_build_bswap(ctx, v, "stored64"), bench_elem(b, u64, out, i));
    anvil_value_t *words = anvil_build_bitcast(ctx, bench_elem(b, u64, out, n), anvil_type_ptr(ctx, u32), "words");
    anvil_build_store(ctx, anvil_build_bswap(ctx, v32, "stored32"), bench_elem(b, u32, words, i));

    h = mix(b, h, trips(b, fn, v32, ANVIL_OP_AND, "clear32"));
    h = mix(b, h, trips(b, fn, v, ANVIL_OP_AND, "clear64"));
    h = mix(b, h, trips(b, fn, v32, ANVIL_OP_SHR, "right32"));
    h = mix(b, h, trips(b, fn, v, ANVIL_OP_SHR, "right64"));
    h = mix(b, h, trips(b, fn, v, ANVIL_OP_SHL, "left64"));

    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), h };
    bench_loop_close(&outer, next);
    return anvil_build_ret(ctx, hash);
}
