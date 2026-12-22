/* uint64_t kbits(const uint64_t *words, size_t n):
 *     uint64_t sum = 0;
 *     for (i = 0; i < n; i++) {
 *         uint64_t w = words[i];
 *         sum += ctpop(w) << 8;
 *         sum += ctlz(w) << 16;
 *         sum ^= bswap(w);
 *         for (; w != 0; w &= w - 1)
 *             sum += cttz(w);
 *     }
 *     return sum;
 * A bitset scan: the counts are defined for zero (its width), so the IR
 * needs no test where C's builtins do. */
#include "../kit.h"

bool bench_build_bits(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *u64 = anvil_type_u64(ctx);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, u64), b->uindex };
    anvil_func_t *fn = bench_func(b, "kbits", u64, params, 2);
    if (!fn)
        return false;
    anvil_value_t *words = bench_param(fn, 0), *n = bench_param(fn, 1);
    anvil_value_t *zero = anvil_const_u64(ctx, 0);

    bench_loop_t outer;
    bench_loop_open(b, &outer, fn, "words");
    anvil_value_t *i = bench_loop_carry(&outer, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *sum = bench_loop_carry(&outer, u64, zero);
    bench_loop_test(&outer, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *w = anvil_build_load(ctx, u64, bench_elem(b, u64, words, i), "w");
    anvil_value_t *population = anvil_build_shl(ctx, anvil_build_ctpop(ctx, w, "population"), anvil_const_u64(ctx, 8), "population8");
    anvil_value_t *leading = anvil_build_shl(ctx, anvil_build_ctlz(ctx, w, "leading"), anvil_const_u64(ctx, 16), "leading16");
    anvil_value_t *counted = anvil_build_add(ctx, anvil_build_add(ctx, sum, population, "sum1"), leading, "sum2");
    anvil_value_t *swapped = anvil_build_xor(ctx, counted, anvil_build_bswap(ctx, w, "swapped"), "sum3");

    bench_loop_t bits;
    bench_loop_open(b, &bits, fn, "bits");
    anvil_value_t *rest = bench_loop_carry(&bits, u64, w);
    anvil_value_t *total = bench_loop_carry(&bits, u64, swapped);
    bench_loop_test(&bits, anvil_build_cmp_ne(ctx, rest, zero, "set"));
    anvil_value_t *bit_next[] = {
        anvil_build_and(ctx, rest, anvil_build_sub(ctx, rest, anvil_const_u64(ctx, 1), "below"), "cleared"),
        anvil_build_add(ctx, total, anvil_build_cttz(ctx, rest, "trailing"), "total1"),
    };
    bench_loop_close(&bits, bit_next);

    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), total };
    bench_loop_close(&outer, next);
    return anvil_build_ret(ctx, sum);
}
