/* uint32_t ksum8(const uint8_t *a, int32_t n):
 *     uint32_t s = 0; for (i = 0; i < n; i++) s += a[i]; return s;
 * int32_t ksum16(const int16_t *h, int32_t n):
 *     int32_t s = 0; for (i = 0; i < n; i++) s += h[i]; return s;
 * (Narrow elements summed into wider accumulators: the bytes zero-extended,
 * their sum wrapping; the halfwords sign-extended, in C's int arithmetic.) */
#include "../kit.h"

static bool build_sum(bench_t *b, const char *name, anvil_type_t *elem, anvil_type_t *sum, bool sign)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, elem), b->i32 };
    anvil_func_t *fn = bench_func(b, name, sum, params, 2);
    if (!fn)
        return false;
    anvil_value_t *base = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *s = bench_loop_carry(&loop, sum, sign ? anvil_const_i32(ctx, 0) : anvil_const_u32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *element = anvil_build_load(ctx, elem, bench_elem(b, elem, base, bench_to_index(b, i, b->index, true)), "element");
    anvil_value_t *wide = sign ? anvil_build_sext(ctx, element, sum, "wide") : anvil_build_zext(ctx, element, sum, "wide");
    anvil_value_t *total = anvil_build_add(ctx, s, wide, "s1");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), sign ? bench_nw(total) : total };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, s);
}

bool bench_build_sums(bench_t *b)
{
    return build_sum(b, "ksum8", b->u8, b->u32, false) && build_sum(b, "ksum16", b->i16, b->i32, true);
}
