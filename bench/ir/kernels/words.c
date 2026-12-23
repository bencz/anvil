/* uint32_t kwords(const uint8_t *s, size_t n):
 *     h = 0;
 *     for (i = 0; i < n; i++) { uint32_t c = s[i];
 *         k = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? 1 : c >= '0' && c <= '9' ? 2 : 3;
 *         h = h * 31 + k + (((c >> 4) & 15) << 4) + (((c & 0x7ffff) * 0x12345678) & 0xfffff); }
 *     return h;
 * Character classes as C's && and || write them (chains of branches over
 * two ranges each), and masks of shifted and multiplied fields. */
#include "../kit.h"

/* A branch on lo <= c, then one on c <= hi in a block of its own: `in` on
 * success, `out` on failure.  Returns the second block. */
static anvil_block_t *branch_on_range(anvil_ctx_t *ctx, anvil_func_t *fn, anvil_value_t *c, uint32_t low, uint32_t high, anvil_block_t *in,
                                      anvil_block_t *out)
{
    anvil_block_t *upper = anvil_block_create(fn, "range.high");
    anvil_build_br_cond(ctx, anvil_build_cmp_uge(ctx, c, anvil_const_u32(ctx, low), "low"), upper, out);
    anvil_set_insert_point(ctx, upper);
    anvil_build_br_cond(ctx, anvil_build_cmp_ule(ctx, c, anvil_const_u32(ctx, high), "high"), in, out);
    return upper;
}

bool bench_build_words(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->u8), b->uindex };
    anvil_func_t *fn = bench_func(b, "kwords", b->u32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *s = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t chars;
    bench_loop_open(b, &chars, fn, "chars");
    anvil_value_t *i = bench_loop_carry(&chars, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *h = bench_loop_carry(&chars, b->u32, anvil_const_u32(ctx, 0));
    bench_loop_test(&chars, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *c = anvil_build_zext(ctx, anvil_build_load(ctx, b->u8, bench_elem(b, b->u8, s, i), "byte"), b->u32, "c");
    anvil_block_t *capital = anvil_block_create(fn, "capital");
    anvil_block_t *numeral = anvil_block_create(fn, "numeral");
    anvil_block_t *letter = anvil_block_create(fn, "letter");
    anvil_block_t *digit = anvil_block_create(fn, "digit");
    anvil_block_t *join = anvil_block_create(fn, "join");
    branch_on_range(ctx, fn, c, 'a', 'z', letter, capital);
    anvil_set_insert_point(ctx, capital);
    branch_on_range(ctx, fn, c, 'A', 'Z', letter, numeral);
    anvil_set_insert_point(ctx, numeral);
    anvil_block_t *numeral_high = branch_on_range(ctx, fn, c, '0', '9', digit, join);
    anvil_set_insert_point(ctx, letter);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, digit);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *kind = anvil_build_phi(ctx, b->u32, "kind");
    anvil_phi_add_incoming(kind, anvil_const_u32(ctx, 1), letter);
    anvil_phi_add_incoming(kind, anvil_const_u32(ctx, 2), digit);
    anvil_phi_add_incoming(kind, anvil_const_u32(ctx, 3), numeral);
    anvil_phi_add_incoming(kind, anvil_const_u32(ctx, 3), numeral_high);
    anvil_value_t *nibble = anvil_build_and(ctx, anvil_build_shr(ctx, c, anvil_const_u32(ctx, 4), "high"), anvil_const_u32(ctx, 15), "nibble");
    anvil_value_t *placed = anvil_build_shl(ctx, nibble, anvil_const_u32(ctx, 4), "placed");
    anvil_value_t *low = anvil_build_and(ctx, c, anvil_const_u32(ctx, 0x7ffff), "low");
    anvil_value_t *product = anvil_build_mul(ctx, low, anvil_const_u32(ctx, 0x12345678u), "product");
    anvil_value_t *field = anvil_build_and(ctx, product, anvil_const_u32(ctx, 0xfffff), "field");
    anvil_value_t *mixed = anvil_build_add(ctx, anvil_build_mul(ctx, h, anvil_const_u32(ctx, 31), "h31"), kind, "h1");
    anvil_value_t *summed = anvil_build_add(ctx, anvil_build_add(ctx, mixed, placed, "h2"), field, "h3");
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), summed };
    bench_loop_close(&chars, next);
    return anvil_build_ret(ctx, h);
}
