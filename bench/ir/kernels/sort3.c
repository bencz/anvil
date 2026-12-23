/* uint32_t ksort3(int32_t *a, int32_t n):
 *     h = 2166136261;
 *     for (i = 0; i < n; i++) {
 *         t = a + (i & 1023) * 3;
 *         t[1] = t[1] * 1103515245 + i;  (wrapping)
 *         if (t[0] > t[1]) swap(t[0], t[1]);
 *         if (t[1] > t[2]) swap(t[1], t[2]);
 *         if (t[0] > t[1]) swap(t[0], t[1]);
 *         h = (h ^ t[0] ^ t[2]) * 16777619;
 *     }
 *     return h;
 * A sorting network on memory, as C writes it: each test and swap loads
 * its elements, so the loads after a swap's join read what one path stored
 * and the other loaded. */
#include "../kit.h"

static anvil_value_t *element(bench_t *b, anvil_value_t *triple, int64_t index)
{
    return bench_elem(b, b->i32, triple, bench_index_const(b, b->index, index));
}

/* if (t[first] > t[second]) swap them; insertion continues after it. */
static void compare_swap(bench_t *b, anvil_func_t *fn, anvil_value_t *triple, int64_t first, int64_t second)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_block_t *swap = anvil_block_create(fn, "swap"), *done = anvil_block_create(fn, "swapped");
    anvil_value_t *x = anvil_build_load(ctx, b->i32, element(b, triple, first), "x");
    anvil_value_t *y = anvil_build_load(ctx, b->i32, element(b, triple, second), "y");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, y, "out_of_order"), swap, done);
    anvil_set_insert_point(ctx, swap);
    anvil_value_t *s = anvil_build_load(ctx, b->i32, element(b, triple, first), "s");
    anvil_build_store(ctx, anvil_build_load(ctx, b->i32, element(b, triple, second), "u"), element(b, triple, first));
    anvil_build_store(ctx, s, element(b, triple, second));
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, done);
}

bool bench_build_sort3(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->i32 };
    anvil_func_t *fn = bench_func(b, "ksort3", b->u32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "rounds");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *h = bench_loop_carry(&loop, b->u32, anvil_const_u32(ctx, 2166136261u));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *low = anvil_build_and(ctx, i, anvil_const_i32(ctx, 1023), "low");
    anvil_value_t *slot = bench_nw(anvil_build_mul(ctx, low, anvil_const_i32(ctx, 3), "slot"));
    anvil_value_t *triple = bench_elem(b, b->i32, a, bench_to_index(b, slot, b->index, true));
    anvil_value_t *middle = anvil_build_load(ctx, b->i32, element(b, triple, 1), "middle");
    anvil_value_t *scaled = anvil_build_mul(ctx, middle, anvil_const_i32(ctx, 1103515245), "scaled");
    anvil_build_store(ctx, anvil_build_add(ctx, scaled, i, "scrambled"), element(b, triple, 1));
    compare_swap(b, fn, triple, 0, 1);
    compare_swap(b, fn, triple, 1, 2);
    compare_swap(b, fn, triple, 0, 1);
    anvil_value_t *least = anvil_build_bitcast(ctx, anvil_build_load(ctx, b->i32, element(b, triple, 0), "least"), b->u32, "uleast");
    anvil_value_t *greatest = anvil_build_bitcast(ctx, anvil_build_load(ctx, b->i32, element(b, triple, 2), "greatest"), b->u32, "ugreatest");
    anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_xor(ctx, h, least, "hl"), greatest, "hlg");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")),
                              anvil_build_mul(ctx, mixed, anvil_const_u32(ctx, 16777619u), "h1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, h);
}
