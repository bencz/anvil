/* void ktails(int32_t *dst, const int32_t *src, int32_t n):
 *     for (i = 0; i < n; i++) dst[i] = src[i] * 3 + 1;
 * The driver calls it with short odd trip counts (1 to 15), so the cost
 * is the loop's entry and its remainder, not its vector body. */
#include "../kit.h"

bool bench_build_tails(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pi32 = anvil_type_ptr(ctx, b->i32);
    anvil_type_t *params[] = { pi32, pi32, b->i32 };
    anvil_func_t *fn = bench_func(b, "ktails", NULL, params, 3);
    if (!fn)
        return false;
    anvil_value_t *dst = bench_param(fn, 0), *src = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *v = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, src, index), "v");
    anvil_value_t *triple = bench_nw(anvil_build_mul(ctx, v, anvil_const_i32(ctx, 3), "triple"));
    anvil_build_store(ctx, bench_nw(anvil_build_add(ctx, triple, anvil_const_i32(ctx, 1), "result")), bench_elem(b, b->i32, dst, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}
