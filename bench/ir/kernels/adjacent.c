/* void kadjacent(int32_t *a, uint32_t *b, int32_t n, int32_t k):
 *     for (i = 0; i < n; i++) a[i] += k;
 *     for (j = 0; j < n; j++) b[j] += a[j] ^ k;  (wrapping)
 * Two loops in sequence: the first loop's exit leads straight to the
 * second loop's header (its exit block holds only the branch). */
#include "../kit.h"

bool bench_build_adjacent(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, b->i32);
    anvil_type_t *params[] = { pointer, pointer, b->i32, b->i32 };
    anvil_func_t *fn = bench_func(b, "kadjacent", NULL, params, 4);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *bv = bench_param(fn, 1), *n = bench_param(fn, 2), *k = bench_param(fn, 3);

    bench_loop_t first;
    bench_loop_open(b, &first, fn, "add");
    anvil_value_t *i = bench_loop_carry(&first, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&first, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *ap = bench_elem(b, b->i32, a, bench_to_index(b, i, b->index, true));
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, b->i32, ap, "ai"), k, "sum"), ap);
    anvil_value_t *next_i[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&first, next_i);

    bench_loop_t second;
    bench_loop_open(b, &second, fn, "mix");
    anvil_value_t *j = bench_loop_carry(&second, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&second, anvil_build_cmp_lt(ctx, j, n, "more"));
    anvil_value_t *index = bench_to_index(b, j, b->index, true);
    anvil_value_t *aj = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, index), "aj");
    anvil_value_t *bp = bench_elem(b, b->i32, bv, index);
    anvil_value_t *mixed = anvil_build_add(ctx, anvil_build_load(ctx, b->i32, bp, "bj"), anvil_build_xor(ctx, aj, k, "flipped"), "mixed");
    anvil_build_store(ctx, mixed, bp);
    anvil_value_t *next_j[] = { bench_nw(anvil_build_add(ctx, j, anvil_const_i32(ctx, 1), "j1")) };
    bench_loop_close(&second, next_j);
    return anvil_build_ret_void(ctx);
}
