/* int32_t ksides(const int32_t *a, int32_t *b, const int32_t *w, int32_t n):
 *     s = 0;
 *     for (i = 0; i < n; i++) {
 *         v = a[i];
 *         if (v > 0) { x = w[i]; b[i] = x + v; s += x; }
 *         else { x = w[i]; b[i] = x - v; s -= x; }
 *     }
 *     return s;  (wrapping)
 * Both sides begin with the same address and load and end with a store to
 * one address, as a C front end builds them: moved out of the sides, what
 * is left is a select. */
#include "../kit.h"

bool bench_build_sides(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, b->i32);
    anvil_type_t *params[] = { pointer, pointer, pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, "ksides", b->i32, params, 4);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *out = bench_param(fn, 1), *w = bench_param(fn, 2), *n = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "items");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *s = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *v = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, index), "v");
    anvil_block_t *sides[2] = { anvil_block_create(fn, "positive"), anvil_block_create(fn, "other") };
    anvil_block_t *join = anvil_block_create(fn, "join");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, v, anvil_const_i32(ctx, 0), "positive"), sides[0], sides[1]);
    anvil_value_t *sums[2];
    for (int side = 0; side < 2; side++) {
        anvil_set_insert_point(ctx, sides[side]);
        anvil_value_t *x = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, w, index), "x");
        anvil_value_t *stored = side ? anvil_build_sub(ctx, x, v, "less") : anvil_build_add(ctx, x, v, "more");
        anvil_build_store(ctx, stored, bench_elem(b, b->i32, out, index));
        sums[side] = side ? anvil_build_sub(ctx, s, x, "s.less") : anvil_build_add(ctx, s, x, "s.more");
        anvil_build_br(ctx, join);
    }
    anvil_set_insert_point(ctx, join);
    anvil_value_t *merged = anvil_build_phi(ctx, b->i32, "merged");
    anvil_phi_add_incoming(merged, sums[0], sides[0]);
    anvil_phi_add_incoming(merged, sums[1], sides[1]);
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), merged };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, s);
}
