/* int64_t khinted(const int32_t *a, size_t n, int32_t limit, int64_t *over):
 *     int64_t sum = 0;
 *     for (i = 0; i < n; i++) {
 *         int32_t x = a[i];
 *         if (__builtin_expect(x > limit, 0)) { *over += x; x = limit; }
 *         sum += x;
 *     }
 *     return sum;
 * A branch only its weights call rare (no heuristic decides a compare of two
 * values): the hot path falls through and the store stays off it. */
#include "../kit.h"

bool bench_build_hinted(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->uindex, b->i32, anvil_type_ptr(ctx, b->i64) };
    anvil_func_t *fn = bench_func(b, "khinted", b->i64, params, 4);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1), *limit = bench_param(fn, 2), *over = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, i), "x");
    anvil_block_t *body = loop.body;
    anvil_block_t *clip = anvil_block_create(fn, "clip"), *join = anvil_block_create(fn, "join");
    anvil_build_br_cond(ctx, anvil_build_cmp_gt(ctx, x, limit, "above"), clip, join);
    uint32_t weights[2] = { 1, ANVIL_BRANCH_HINT_WEIGHT };
    if (anvil_block_set_branch_weights(body, weights, 2) != ANVIL_OK)
        return false;
    anvil_set_insert_point(ctx, clip);
    anvil_value_t *total = anvil_build_load(ctx, b->i64, over, "total");
    anvil_build_store(ctx, bench_nw(anvil_build_add(ctx, total, anvil_build_sext(ctx, x, b->i64, "wide"), "total1")), over);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *value = anvil_build_phi(ctx, b->i32, "value");
    anvil_phi_add_incoming(value, x, body);
    anvil_phi_add_incoming(value, limit, clip);
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"),
                              bench_nw(anvil_build_add(ctx, sum, anvil_build_sext(ctx, value, b->i64, "wide"), "sum1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, sum);
}
