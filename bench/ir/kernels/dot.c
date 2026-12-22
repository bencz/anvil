/* int32_t kdot8(const int8_t *a, const int8_t *b, int32_t n):
 * int32_t kdot16(const int16_t *a, const int16_t *b, int32_t n):
 *     int32_t s = 0; for (i = 0; i < n; i++) s += a[i] * b[i]; return s;
 * (C's int arithmetic: each element widened, the products summed in 32
 * bits.) */
#include "../kit.h"

static bool build_narrow_dot(bench_t *b, const char *name, anvil_type_t *elem)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, elem);
    anvil_type_t *params[] = { pointer, pointer, b->i32 };
    anvil_func_t *fn = bench_func(b, name, b->i32, params, 3);
    if (!fn)
        return false;
    anvil_value_t *x = bench_param(fn, 0), *y = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *s = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *xi = anvil_build_sext(ctx, anvil_build_load(ctx, elem, bench_elem(b, elem, x, index), "xi"), b->i32, "xw");
    anvil_value_t *yi = anvil_build_sext(ctx, anvil_build_load(ctx, elem, bench_elem(b, elem, y, index), "yi"), b->i32, "yw");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")),
                              bench_nw(anvil_build_add(ctx, s, bench_nw(anvil_build_mul(ctx, xi, yi, "prod")), "s1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, s);
}

bool bench_build_dot8(bench_t *b)
{
    return build_narrow_dot(b, "kdot8", b->i8);
}

bool bench_build_dot16(bench_t *b)
{
    return build_narrow_dot(b, "kdot16", b->i16);
}
