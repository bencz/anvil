/* const uint8_t *kfind(const uint8_t *p, size_t n, uint32_t key):
 *     for (; n != 0; n--, p++) if (*p == key) return p;  return 0
 * A counted loop with a break (memchr's shape): the count is read only by
 * its own test, so a decrement-and-branch counter can take it, the loop
 * leaving on its test of a byte too. */
#include "../kit.h"

bool bench_build_find(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *bytes = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *params[] = { bytes, b->uindex, b->u32 };
    anvil_func_t *fn = bench_func(b, "kfind", bytes, params, 3);
    if (!fn)
        return false;
    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "bytes");
    anvil_value_t *p = bench_loop_carry(&loop, bytes, bench_param(fn, 0));
    anvil_value_t *n = bench_loop_carry(&loop, b->uindex, bench_param(fn, 1));
    bench_loop_test(&loop, anvil_build_cmp_ne(ctx, n, bench_index_const(b, b->uindex, 0), "more"));
    anvil_value_t *c = anvil_build_zext(ctx, anvil_build_load(ctx, b->u8, p, "byte"), b->u32, "c");
    anvil_block_t *found = anvil_block_create(fn, "found"), *next_byte = anvil_block_create(fn, "next");
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, c, bench_param(fn, 2), "hit"), found, next_byte);
    anvil_set_insert_point(ctx, found);
    anvil_build_ret(ctx, p);
    anvil_set_insert_point(ctx, next_byte);
    anvil_value_t *next[] = { bench_elem(b, b->u8, p, bench_index_const(b, b->index, 1)),
                              anvil_build_sub(ctx, n, bench_index_const(b, b->uindex, 1), "left") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, anvil_const_null(ctx, bytes));
}
