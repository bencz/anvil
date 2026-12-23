/* Variadic callees with short argument lists:
 *     int32_t kvsum(int32_t tag, ...)   three int32_t: (a + 3 * b + 5 * c) ^ tag
 *     double kvmix(int32_t tag, ...)    int32_t x, double y, int32_t z, double w: x * y + z * w + tag
 * so the cost is the prologue that homes the argument registers and
 * va_start's cursor. */
#include "../kit.h"

static anvil_func_t *variadic_func(bench_t *b, const char *name, anvil_type_t *ret)
{
    anvil_type_t *params[] = { b->i32 };
    anvil_func_t *func = anvil_func_create(b->mod, name, anvil_type_func(b->ctx, ret, params, 1, true), ANVIL_LINK_EXTERNAL);
    if (func)
        anvil_set_insert_point(b->ctx, anvil_func_get_entry(func));
    return func;
}

static anvil_value_t *next_argument(bench_t *b, anvil_value_t *cursor, anvil_type_t *type)
{
    anvil_value_t *slot = anvil_build_va_arg(b->ctx, cursor, type, "arg.at");
    return slot ? anvil_build_load(b->ctx, type, slot, "arg") : NULL;
}

static anvil_value_t *open_cursor(bench_t *b)
{
    anvil_value_t *cursor = anvil_build_alloca(b->ctx, anvil_type_ptr(b->ctx, b->i8), "ap");
    return cursor && anvil_build_store(b->ctx, anvil_build_va_start(b->ctx, "start"), cursor) ? cursor : NULL;
}

bool bench_build_variadic(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_func_t *sum = variadic_func(b, "kvsum", b->i32);
    anvil_value_t *cursor = sum ? open_cursor(b) : NULL;
    anvil_value_t *x = cursor ? next_argument(b, cursor, b->i32) : NULL;
    anvil_value_t *y = x ? next_argument(b, cursor, b->i32) : NULL;
    anvil_value_t *z = y ? next_argument(b, cursor, b->i32) : NULL;
    if (!z)
        return false;
    anvil_value_t *total = bench_nw(anvil_build_add(ctx, x, bench_nw(anvil_build_mul(ctx, y, anvil_const_i32(ctx, 3), "y3")), "xy"));
    total = bench_nw(anvil_build_add(ctx, total, bench_nw(anvil_build_mul(ctx, z, anvil_const_i32(ctx, 5), "z5")), "xyz"));
    if (!anvil_build_ret(ctx, anvil_build_xor(ctx, total, bench_param(sum, 0), "tagged")))
        return false;

    anvil_func_t *mix = variadic_func(b, "kvmix", b->f64);
    cursor = mix ? open_cursor(b) : NULL;
    anvil_value_t *i = cursor ? next_argument(b, cursor, b->i32) : NULL;
    anvil_value_t *f = i ? next_argument(b, cursor, b->f64) : NULL;
    anvil_value_t *j = f ? next_argument(b, cursor, b->i32) : NULL;
    anvil_value_t *g = j ? next_argument(b, cursor, b->f64) : NULL;
    if (!g)
        return false;
    anvil_value_t *first = anvil_build_fmul(ctx, anvil_build_sitofp(ctx, i, b->f64, "i.f"), f, "if");
    anvil_value_t *second = anvil_build_fmul(ctx, anvil_build_sitofp(ctx, j, b->f64, "j.f"), g, "jg");
    anvil_value_t *tag = anvil_build_sitofp(ctx, bench_param(mix, 0), b->f64, "tag.f");
    return anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_build_fadd(ctx, first, second, "products"), tag, "mixed"));
}
