/* uint32_t kproduct(uint32_t n, uint32_t seed) { return n == 0 ? seed : (2 * n + 1) * kproduct(n - 1, seed); } */
#include "../kit.h"

bool bench_build_product(bench_t *b)
{
    anvil_type_t *params[] = { b->u32, b->u32 };
    anvil_func_t *fn = bench_func(b, "kproduct", b->u32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *n = bench_param(fn, 0), *seed = bench_param(fn, 1);
    anvil_block_t *base = anvil_block_create(fn, "base"), *recurse = anvil_block_create(fn, "recurse");
    anvil_build_br_cond(b->ctx, anvil_build_cmp_eq(b->ctx, n, anvil_const_u32(b->ctx, 0), "done"), base, recurse);

    anvil_set_insert_point(b->ctx, base);
    anvil_build_ret(b->ctx, seed);

    anvil_set_insert_point(b->ctx, recurse);
    anvil_value_t *twice = anvil_build_add(b->ctx, n, n, "twice");
    anvil_value_t *odd = anvil_build_add(b->ctx, twice, anvil_const_u32(b->ctx, 1), "odd");
    anvil_value_t *args[] = { anvil_build_sub(b->ctx, n, anvil_const_u32(b->ctx, 1), "next"), seed };
    anvil_value_t *rest = bench_call(b, fn, args, 2);
    return anvil_build_ret(b->ctx, anvil_build_mul(b->ctx, odd, rest, "product"));
}
