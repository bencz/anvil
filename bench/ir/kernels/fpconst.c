/* int32_t kfp_count;
 * static const double kfp_table[8] = {0.5, 1.25, -2.0, 3.0, 0.125, -0.75, 100.0, 1.03125};
 * double kfpconst(const int32_t *v, int32_t n):
 *     double acc = 0.0; float facc = 0.0f;
 *     for (i = 0; i < n; i++) {
 *         double x = v[i], y = x * 1.5 + kfp_table[v[i] & 7];
 *         y = y > 100.0 ? y - 100.0 : y;
 *         acc += y * 0.25;
 *         facc += (float)x * 0.0078125f;
 *         kfp_count += y < 0.0;
 *     }
 *     return acc + facc;
 * Floating-point literals (ones an instruction encodes, ones it does not,
 * zero), a constant table and a global counter.  Every value is a short
 * binary fraction, so fused and separate rounding agree. */
#include "../kit.h"

bool bench_build_fpconst(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *f32 = anvil_type_f32(ctx);
    static const double table[] = { 0.5, 1.25, -2.0, 3.0, 0.125, -0.75, 100.0, 1.03125 };
    enum { TABLE_SIZE = sizeof(table) / sizeof(table[0]) };
    anvil_value_t *elements[TABLE_SIZE];
    for (size_t i = 0; i < TABLE_SIZE; i++)
        elements[i] = anvil_const_f64(ctx, table[i]);
    anvil_type_t *table_type = anvil_type_array(ctx, b->f64, TABLE_SIZE);
    anvil_value_t *lookup = anvil_module_add_global(b->mod, "kfp_table", table_type, ANVIL_LINK_INTERNAL);
    anvil_value_t *count = anvil_module_add_global(b->mod, "kfp_count", b->i32, ANVIL_LINK_EXTERNAL);
    if (!lookup || !count || !anvil_global_set_initializer(lookup, anvil_const_array(ctx, b->f64, elements, TABLE_SIZE)) ||
        !anvil_global_set_constant(lookup, true) || !anvil_global_set_initializer(count, anvil_const_i32(ctx, 0)))
        return false;

    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->i32 };
    anvil_func_t *fn = bench_func(b, "kfpconst", b->f64, params, 2);
    if (!fn)
        return false;
    /* C's default under the reference compiler: a*b + c may fuse. */
    anvil_func_set_fp_contraction(fn, true);
    anvil_value_t *v = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "loop");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *acc = bench_loop_carry(&loop, b->f64, anvil_const_f64(ctx, 0.0));
    anvil_value_t *facc = bench_loop_carry(&loop, f32, anvil_const_f32(ctx, 0.0f));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *item = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, v, bench_to_index(b, i, b->index, true)), "item");
    anvil_value_t *x = anvil_build_sitofp(ctx, item, b->f64, "x");
    anvil_value_t *slot = bench_to_index(b, anvil_build_and(ctx, item, anvil_const_i32(ctx, TABLE_SIZE - 1), "slot"), b->index, true);
    anvil_value_t *element[] = { bench_index_const(b, b->index, 0), slot };
    anvil_value_t *entry = anvil_build_load(ctx, b->f64, anvil_build_gep(ctx, table_type, lookup, element, 2, "element"), "entry");
    anvil_value_t *y = anvil_build_fadd(ctx, anvil_build_fmul(ctx, x, anvil_const_f64(ctx, 1.5), "scaled"), entry, "y");
    anvil_value_t *hundred = anvil_const_f64(ctx, 100.0);
    anvil_value_t *wrapped = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, y, hundred, "over"),
                                                anvil_build_fsub(ctx, y, hundred, "less"), y, "wrapped");
    anvil_value_t *sum = anvil_build_fadd(ctx, acc, anvil_build_fmul(ctx, wrapped, anvil_const_f64(ctx, 0.25), "quarter"), "sum");
    anvil_value_t *fx = anvil_build_sitofp(ctx, item, f32, "fx");
    anvil_value_t *fsum = anvil_build_fadd(ctx, facc, anvil_build_fmul(ctx, fx, anvil_const_f32(ctx, 0.0078125f), "fscaled"), "fsum");
    anvil_value_t *negative = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, wrapped, anvil_const_f64(ctx, 0.0), "negative");
    anvil_value_t *counted = anvil_build_add(ctx, anvil_build_load(ctx, b->i32, count, "count"), anvil_build_zext(ctx, negative, b->i32, "one"), "counted");
    anvil_build_store(ctx, counted, count);
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), sum, fsum };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, anvil_build_fadd(ctx, acc, anvil_build_fpext(ctx, facc, b->f64, "wide"), "result"));
}
