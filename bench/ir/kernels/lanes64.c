/* void klanes64(uint64_t *dst, const uint64_t *a, const uint64_t *b, int32_t n):
 *     for (i = 0; i < n; i++) {
 *         uint64_t p = a[i] * b[i], m = a[i] < b[i] ? a[i] : b[i];
 *         dst[i] = p ^ m ^ (uint64_t)((int64_t)p >> 7);
 *     }
 * 64-bit lane multiplies, unsigned compares and arithmetic shifts: one
 * instruction each with AVX-512 (vpmullq, vpcmpuq, vpsraq), none before. */
#include "../kit.h"

bool bench_build_lanes64(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    /* Unsigned lanes: the compare is unsigned (doc/IR.md). */
    anvil_type_t *u64 = anvil_type_u64(ctx), *pu64 = anvil_type_ptr(ctx, u64);
    anvil_type_t *params[] = { pu64, pu64, pu64, b->i32 };
    anvil_func_t *fn = bench_func(b, "klanes64", NULL, params, 4);
    if (!fn)
        return false;
    anvil_value_t *dst = bench_param(fn, 0), *a = bench_param(fn, 1), *other = bench_param(fn, 2), *n = bench_param(fn, 3);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *x = anvil_build_load(ctx, u64, bench_elem(b, u64, a, index), "x");
    anvil_value_t *y = anvil_build_load(ctx, u64, bench_elem(b, u64, other, index), "y");
    anvil_value_t *product = anvil_build_mul(ctx, x, y, "product");
    anvil_value_t *least = anvil_build_select(ctx, anvil_build_cmp_ult(ctx, x, y, "below"), x, y, "least");
    anvil_value_t *shifted = anvil_build_sar(ctx, product, anvil_const_u64(ctx, 7), "shifted");
    anvil_value_t *mixed = anvil_build_xor(ctx, anvil_build_xor(ctx, product, least, "mixed"), shifted, "result");
    anvil_build_store(ctx, mixed, bench_elem(b, u64, dst, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}
