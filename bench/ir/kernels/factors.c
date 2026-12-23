/* Products of the elements, wrapping:
 *     uint32_t kfactors32(const uint32_t *a, int32_t n)   p = 1; for (i = 0; i < n; i++) p *= a[i]; return p;
 *     uint16_t kfactors16(const uint16_t *a, int32_t n)   the same in 16 bits */
#include "../kit.h"

static bool build_factors(bench_t *b, const char *name, anvil_type_t *element, anvil_value_t *one)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *params[] = { pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, name, element, params, 2);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *p = bench_loop_carry(&loop, element, one);
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *ai = anvil_build_load(ctx, element, bench_elem(b, element, a, index), "ai");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), anvil_build_mul(ctx, p, ai, "p1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, p);
}

bool bench_build_factors(bench_t *b)
{
    return build_factors(b, "kfactors32", b->u32, anvil_const_u32(b->ctx, 1)) && build_factors(b, "kfactors16", b->u16, anvil_const_u16(b->ctx, 1));
}
