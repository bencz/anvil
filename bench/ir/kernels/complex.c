/* Small records by value across calls:
 *     complex_t kcstep(complex_t z, complex_t c) { return z * z + c; }
 *     pair_t kspan(pair_t p, int32_t v) { return {min(p.lo, v), max(p.hi, v)}; }
 * with complex_t { double re, im; } and pair_t { int32_t lo, hi; }, both
 * by value (BYVAL arguments, SRET results), so the cost is how the records
 * enter and leave the calls. */
#include "../kit.h"

static void set_field(bench_t *b, anvil_type_t *record, anvil_value_t *object, unsigned index, anvil_value_t *value)
{
    anvil_build_store(b->ctx, value, anvil_build_struct_gep(b->ctx, record, object, index, "field.at"));
}

static anvil_func_t *record_func(bench_t *b, const char *name, anvil_type_t **params, const anvil_param_attr_t *attrs, size_t count)
{
    anvil_type_t *type = anvil_type_func_attrs(b->ctx, b->void_type, params, attrs, count, false, ANVIL_CC_DEFAULT);
    anvil_func_t *func = type ? anvil_func_create(b->mod, name, type, ANVIL_LINK_EXTERNAL) : NULL;
    if (func)
        anvil_set_insert_point(b->ctx, anvil_func_get_entry(func));
    return func;
}

bool bench_build_complex(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *reals[] = { b->f64, b->f64 }, *ints[] = { b->i32, b->i32 };
    anvil_type_t *complex = anvil_type_struct(ctx, "complex", reals, 2), *pair = anvil_type_struct(ctx, "pair", ints, 2);
    anvil_type_t *complex_p = anvil_type_ptr(ctx, complex), *pair_p = anvil_type_ptr(ctx, pair);

    anvil_type_t *step_params[] = { complex_p, complex_p, complex_p };
    const anvil_param_attr_t step_attrs[] = { ANVIL_PARAM_SRET, ANVIL_PARAM_BYVAL, ANVIL_PARAM_BYVAL };
    anvil_func_t *step = record_func(b, "kcstep", step_params, step_attrs, 3);
    if (!step)
        return false;
    anvil_value_t *result = bench_param(step, 0), *z = bench_param(step, 1), *c = bench_param(step, 2);
    anvil_value_t *re = bench_field(b, complex, z, 0, b->f64), *im = bench_field(b, complex, z, 1, b->f64);
    anvil_value_t *square = anvil_build_fsub(ctx, anvil_build_fmul(ctx, re, re, "rr"), anvil_build_fmul(ctx, im, im, "ii"), "square");
    anvil_value_t *cross = anvil_build_fmul(ctx, anvil_build_fmul(ctx, re, im, "ri"), anvil_const_f64(ctx, 2.0), "cross");
    set_field(b, complex, result, 0, anvil_build_fadd(ctx, square, bench_field(b, complex, c, 0, b->f64), "next.re"));
    set_field(b, complex, result, 1, anvil_build_fadd(ctx, cross, bench_field(b, complex, c, 1, b->f64), "next.im"));
    if (!anvil_build_ret_void(ctx))
        return false;

    anvil_type_t *span_params[] = { pair_p, pair_p, b->i32 };
    const anvil_param_attr_t span_attrs[] = { ANVIL_PARAM_SRET, ANVIL_PARAM_BYVAL, ANVIL_PARAM_PLAIN };
    anvil_func_t *span = record_func(b, "kspan", span_params, span_attrs, 3);
    if (!span)
        return false;
    anvil_value_t *out = bench_param(span, 0), *p = bench_param(span, 1), *v = bench_param(span, 2);
    anvil_value_t *lo = bench_field(b, pair, p, 0, b->i32), *hi = bench_field(b, pair, p, 1, b->i32);
    set_field(b, pair, out, 0, anvil_build_select(ctx, anvil_build_cmp_lt(ctx, v, lo, "below"), v, lo, "lo"));
    set_field(b, pair, out, 1, anvil_build_select(ctx, anvil_build_cmp_gt(ctx, v, hi, "above"), v, hi, "hi"));
    return anvil_build_ret_void(ctx);
}
