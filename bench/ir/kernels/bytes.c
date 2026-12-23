/* uint64_t kbytes(const uint8_t *p, size_t n):
 *     h = 0; for (i = 0; i + 8 <= n; i += 8) {
 *     uint32_t le = p[i] | p[i + 1] << 8 | p[i + 2] << 16 | (uint32_t)p[i + 3] << 24;
 *     uint32_t be = (uint32_t)p[i + 4] << 24 | p[i + 5] << 16 | p[i + 6] << 8 | p[i + 7];
 *     h = h * 31 + (((le >> 4) << 4) ^ be) + (((uint64_t)be << 2) << 3); }  return h;
 * Bytes assembled into words in both orders, a shift back clearing low
 * bits and two shifts one way. */
#include "../kit.h"

/* The bytes p[i + first], p[i + first + step], ... (four), each zero
 * extended to u32 and shifted to byte 0, 1, 2, 3 of the word, ORed. */
static anvil_value_t *assemble(bench_t *b, anvil_value_t *p, anvil_value_t *i, int64_t first, int64_t step)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_value_t *word = NULL;
    for (int64_t byte = 0; byte < 4; byte++) {
        anvil_value_t *at = anvil_build_add(ctx, i, bench_index_const(b, b->uindex, first + byte * step), "at");
        anvil_value_t *loaded = anvil_build_load(ctx, b->u8, bench_elem(b, b->u8, p, at), "byte");
        anvil_value_t *wide = anvil_build_zext(ctx, loaded, b->u32, "wide");
        anvil_value_t *placed = byte ? anvil_build_shl(ctx, wide, anvil_const_u32(ctx, (uint32_t)(8 * byte)), "placed") : wide;
        word = word ? anvil_build_or(ctx, word, placed, "word") : placed;
    }
    return word;
}

bool bench_build_bytes(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->u8), b->uindex };
    anvil_func_t *fn = bench_func(b, "kbytes", u64, params, 2);
    if (!fn)
        return false;
    anvil_value_t *p = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "words");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *h = bench_loop_carry(&loop, u64, anvil_const_u64(ctx, 0));
    anvil_value_t *end = anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 8), "end");
    bench_loop_test(&loop, anvil_build_cmp_ule(ctx, end, n, "more"));
    anvil_value_t *le = assemble(b, p, i, 0, 1);
    anvil_value_t *be = assemble(b, p, i, 7, -1);
    anvil_value_t *four = anvil_const_u32(ctx, 4);
    anvil_value_t *cleared = anvil_build_shl(ctx, anvil_build_shr(ctx, le, four, "high"), four, "cleared");
    anvil_value_t *mixed = anvil_build_zext(ctx, anvil_build_xor(ctx, cleared, be, "mixed"), u64, "mixed64");
    anvil_value_t *wide = anvil_build_zext(ctx, be, u64, "be64");
    anvil_value_t *scaled = anvil_build_shl(ctx, anvil_build_shl(ctx, wide, anvil_const_u64(ctx, 2), "twice"), anvil_const_u64(ctx, 3), "scaled");
    anvil_value_t *hashed = anvil_build_mul(ctx, h, anvil_const_u64(ctx, 31), "hashed");
    anvil_value_t *sum = anvil_build_add(ctx, anvil_build_add(ctx, hashed, mixed, "partial"), scaled, "sum");
    anvil_value_t *next[] = { end, sum };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, h);
}
