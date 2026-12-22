/* int32_t kfp_count; int64_t kfp_sum; double kfp_acc; float kfp_facc;
 * static const double kfp_table[8] = {0.5, 1.25, -2.0, 3.0, 0.125, -0.75, 100.0, 1.03125};
 * double kfpconst(int32_t item):
 *     double x = item, y = x * 1.5 + kfp_table[item & 7];
 *     y = y > 100.0 ? y - 100.0 : y;
 *     kfp_acc += y * 0.25;
 *     kfp_facc += (float)x * 0.0078125f;
 *     kfp_count += y < 0.0;
 *     kfp_sum += item;
 *     return y * 0.25 + 1000.5;
 * One element per call, so no constant or global address leaves a loop:
 * floating-point literals (ones an instruction encodes, ones it does not,
 * zero), a constant table and four globals of different sizes, each read
 * and written.  Every value is a short binary fraction, so fused and
 * separate rounding agree. */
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
    anvil_value_t *total = anvil_module_add_global(b->mod, "kfp_sum", b->i64, ANVIL_LINK_EXTERNAL);
    anvil_value_t *acc = anvil_module_add_global(b->mod, "kfp_acc", b->f64, ANVIL_LINK_EXTERNAL);
    anvil_value_t *facc = anvil_module_add_global(b->mod, "kfp_facc", f32, ANVIL_LINK_EXTERNAL);
    if (!lookup || !count || !total || !acc || !facc || !anvil_global_set_initializer(lookup, anvil_const_array(ctx, b->f64, elements, TABLE_SIZE)) ||
        !anvil_global_set_constant(lookup, true) || !anvil_global_set_initializer(count, anvil_const_i32(ctx, 0)) ||
        !anvil_global_set_initializer(total, anvil_const_i64(ctx, 0)) || !anvil_global_set_initializer(acc, anvil_const_f64(ctx, 0.0)) ||
        !anvil_global_set_initializer(facc, anvil_const_f32(ctx, 0.0f)))
        return false;

    anvil_type_t *params[] = { b->i32 };
    anvil_func_t *fn = bench_func(b, "kfpconst", b->f64, params, 1);
    if (!fn)
        return false;
    /* C's default under the reference compiler: a*b + c may fuse. */
    anvil_func_set_fp_contraction(fn, true);
    anvil_value_t *item = bench_param(fn, 0);
    anvil_value_t *x = anvil_build_sitofp(ctx, item, b->f64, "x");
    anvil_value_t *slot = bench_to_index(b, anvil_build_and(ctx, item, anvil_const_i32(ctx, TABLE_SIZE - 1), "slot"), b->index, true);
    anvil_value_t *element[] = { bench_index_const(b, b->index, 0), slot };
    anvil_value_t *entry = anvil_build_load(ctx, b->f64, anvil_build_gep(ctx, table_type, lookup, element, 2, "element"), "entry");
    anvil_value_t *y = anvil_build_fadd(ctx, anvil_build_fmul(ctx, x, anvil_const_f64(ctx, 1.5), "scaled"), entry, "y");
    anvil_value_t *hundred = anvil_const_f64(ctx, 100.0);
    anvil_value_t *wrapped = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, y, hundred, "over"),
                                                anvil_build_fsub(ctx, y, hundred, "less"), y, "wrapped");
    anvil_value_t *quarter = anvil_build_fmul(ctx, wrapped, anvil_const_f64(ctx, 0.25), "quarter");
    anvil_build_store(ctx, anvil_build_fadd(ctx, anvil_build_load(ctx, b->f64, acc, "acc"), quarter, "sum"), acc);
    anvil_value_t *fx = anvil_build_sitofp(ctx, item, f32, "fx");
    anvil_value_t *fscaled = anvil_build_fmul(ctx, fx, anvil_const_f32(ctx, 0.0078125f), "fscaled");
    anvil_build_store(ctx, anvil_build_fadd(ctx, anvil_build_load(ctx, f32, facc, "facc"), fscaled, "fsum"), facc);
    anvil_value_t *negative = anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, wrapped, anvil_const_f64(ctx, 0.0), "negative");
    anvil_value_t *counted = anvil_build_add(ctx, anvil_build_load(ctx, b->i32, count, "count"), anvil_build_zext(ctx, negative, b->i32, "one"), "counted");
    anvil_build_store(ctx, counted, count);
    anvil_value_t *wide = anvil_build_sext(ctx, item, b->i64, "wide");
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, b->i64, total, "total"), wide, "totalled"), total);
    return anvil_build_ret(ctx, anvil_build_fadd(ctx, quarter, anvil_const_f64(ctx, 1000.5), "result"));
}
