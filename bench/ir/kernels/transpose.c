/* void ktranspose(int32_t *m, int32_t count): transposes `count` 4x4
 * matrices in place, one after the other:
 *     for (k = 0; k < count; k++)
 *         for (i = 0; i < 4; i++)
 *             for (j = i + 1; j < 4; j++) swap(m[16k + 4i + j], m[16k + 4j + i]);
 * The triangular nest inside is the one complete unrolling takes whole. */
#include "../kit.h"

bool bench_build_transpose(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pi32 = anvil_type_ptr(ctx, b->i32);
    anvil_type_t *params[] = { pi32, b->i32 };
    anvil_func_t *fn = bench_func(b, "ktranspose", NULL, params, 2);
    if (!fn)
        return false;
    anvil_value_t *m = bench_param(fn, 0), *count = bench_param(fn, 1);
    anvil_value_t *zero = anvil_const_i32(ctx, 0), *one = anvil_const_i32(ctx, 1), *four = anvil_const_i32(ctx, 4);

    bench_loop_t matrices, rows, cols;
    bench_loop_open(b, &matrices, fn, "matrices");
    anvil_value_t *k = bench_loop_carry(&matrices, b->i32, zero);
    bench_loop_test(&matrices, anvil_build_cmp_lt(ctx, k, count, "more"));
    anvil_value_t *base = bench_nw(anvil_build_mul(ctx, k, anvil_const_i32(ctx, 16), "base"));

    bench_loop_open(b, &rows, fn, "rows");
    anvil_value_t *i = bench_loop_carry(&rows, b->i32, zero);
    bench_loop_test(&rows, anvil_build_cmp_lt(ctx, i, four, "more"));
    anvil_value_t *row = bench_nw(anvil_build_add(ctx, base, bench_nw(anvil_build_mul(ctx, i, four, "i4")), "row"));

    anvil_value_t *from = bench_nw(anvil_build_add(ctx, i, one, "from"));
    bench_loop_open(b, &cols, fn, "cols");
    anvil_value_t *j = bench_loop_carry(&cols, b->i32, from);
    bench_loop_test(&cols, anvil_build_cmp_lt(ctx, j, four, "more"));
    anvil_value_t *ij = bench_nw(anvil_build_add(ctx, row, j, "ij"));
    anvil_value_t *ji = bench_nw(anvil_build_add(ctx, bench_nw(anvil_build_add(ctx, base, bench_nw(anvil_build_mul(ctx, j, four, "j4")), "col")), i, "ji"));
    anvil_value_t *upper = bench_elem(b, b->i32, m, bench_to_index(b, ij, b->index, true));
    anvil_value_t *lower = bench_elem(b, b->i32, m, bench_to_index(b, ji, b->index, true));
    anvil_value_t *x = anvil_build_load(ctx, b->i32, upper, "x"), *y = anvil_build_load(ctx, b->i32, lower, "y");
    anvil_build_store(ctx, y, upper);
    anvil_build_store(ctx, x, lower);
    anvil_value_t *jn[] = { bench_nw(anvil_build_add(ctx, j, one, "j1")) };
    bench_loop_close(&cols, jn);

    anvil_value_t *in[] = { bench_nw(anvil_build_add(ctx, i, one, "i1")) };
    bench_loop_close(&rows, in);
    anvil_value_t *kn[] = { bench_nw(anvil_build_add(ctx, k, one, "k1")) };
    bench_loop_close(&matrices, kn);
    return anvil_build_ret_void(ctx);
}
