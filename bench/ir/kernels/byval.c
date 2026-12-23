/* Records by value the caller leaves in memory:
 *     double kboxarea(box_t b, double scale) { return (b.x1 - b.x0) * (b.y1 - b.y0) * scale; }
 *     int64_t kclip(int64_t a, ..., int64_t h, span_t s) { a + ... + h clamped to s }
 * with box_t { double x0, y0, x1, y1; } (the x86-64 SysV memory class, the
 * stack on i386) and span_t { int64_t lo, hi; } after eight integers (on
 * the stack wherever the argument registers run out), both BYVAL and only
 * read, so the cost is how the callee reaches the caller's copy. */
#include "../kit.h"

enum { CLIP_INTEGERS = 8 };

bool bench_build_byval(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *reals[] = { b->f64, b->f64, b->f64, b->f64 }, *wides[] = { b->i64, b->i64 };
    anvil_type_t *box = anvil_type_struct(ctx, "box", reals, 4), *span = anvil_type_struct(ctx, "span", wides, 2);

    anvil_type_t *area_params[] = { anvil_type_ptr(ctx, box), b->f64 };
    const anvil_param_attr_t area_attrs[] = { ANVIL_PARAM_BYVAL, ANVIL_PARAM_PLAIN };
    anvil_type_t *area_type = anvil_type_func_attrs(ctx, b->f64, area_params, area_attrs, 2, false, ANVIL_CC_DEFAULT);
    anvil_func_t *area = area_type ? anvil_func_create(b->mod, "kboxarea", area_type, ANVIL_LINK_EXTERNAL) : NULL;
    if (!area)
        return false;
    anvil_set_insert_point(ctx, anvil_func_get_entry(area));
    anvil_value_t *object = bench_param(area, 0);
    anvil_value_t *width = anvil_build_fsub(ctx, bench_field(b, box, object, 2, b->f64), bench_field(b, box, object, 0, b->f64), "width");
    anvil_value_t *height = anvil_build_fsub(ctx, bench_field(b, box, object, 3, b->f64), bench_field(b, box, object, 1, b->f64), "height");
    if (!anvil_build_ret(ctx, anvil_build_fmul(ctx, anvil_build_fmul(ctx, width, height, "area"), bench_param(area, 1), "scaled")))
        return false;

    anvil_type_t *clip_params[CLIP_INTEGERS + 1];
    anvil_param_attr_t clip_attrs[CLIP_INTEGERS + 1];
    for (size_t index = 0; index < CLIP_INTEGERS; index++) {
        clip_params[index] = b->i64;
        clip_attrs[index] = ANVIL_PARAM_PLAIN;
    }
    clip_params[CLIP_INTEGERS] = anvil_type_ptr(ctx, span);
    clip_attrs[CLIP_INTEGERS] = ANVIL_PARAM_BYVAL;
    anvil_type_t *clip_type = anvil_type_func_attrs(ctx, b->i64, clip_params, clip_attrs, CLIP_INTEGERS + 1, false, ANVIL_CC_DEFAULT);
    anvil_func_t *clip = clip_type ? anvil_func_create(b->mod, "kclip", clip_type, ANVIL_LINK_EXTERNAL) : NULL;
    if (!clip)
        return false;
    anvil_set_insert_point(ctx, anvil_func_get_entry(clip));
    anvil_value_t *sum = bench_param(clip, 0);
    for (size_t index = 1; index < CLIP_INTEGERS; index++)
        sum = anvil_build_add(ctx, sum, bench_param(clip, index), "sum");
    anvil_value_t *bounds = bench_param(clip, CLIP_INTEGERS);
    anvil_value_t *lo = bench_field(b, span, bounds, 0, b->i64), *hi = bench_field(b, span, bounds, 1, b->i64);
    anvil_value_t *raised = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, sum, lo, "below"), lo, sum, "raised");
    return anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_gt(ctx, raised, hi, "above"), hi, raised, "clipped"));
}
