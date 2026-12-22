/* Mixed lane widths, one loop each, y[i] = x[i] converted:
 * widen:  void kwiden_s8(int32_t *y, const int8_t *x, int32_t n)     sign-extended
 *         void kwiden_u16(int32_t *y, const uint16_t *x, int32_t n)  zero-extended
 *         void kwiden_s32(int64_t *y, const int32_t *x, int32_t n)   sign-extended
 *         void kwiden_u8(uint16_t *y, const uint8_t *x, int32_t n)   zero-extended
 * narrow: void knarrow_32to8(int8_t *y, const int32_t *x, int32_t n)    truncated
 *         void knarrow_32to16(int16_t *y, const int32_t *x, int32_t n)
 *         void knarrow_16to8(uint8_t *y, const uint16_t *x, int32_t n)
 *         void knarrow_64to32(int32_t *y, const int64_t *x, int32_t n) */
#include "../kit.h"

static bool build_map(bench_t *b, const char *name, anvil_type_t *from, anvil_type_t *to, bool sign)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, to), anvil_type_ptr(ctx, from), b->i32 };
    anvil_func_t *fn = bench_func(b, name, NULL, params, 3);
    if (!fn)
        return false;
    anvil_value_t *y = bench_param(fn, 0), *x = bench_param(fn, 1), *n = bench_param(fn, 2);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *xi = anvil_build_load(ctx, from, bench_elem(b, from, x, index), "xi");
    anvil_value_t *yi = anvil_type_size(to) < anvil_type_size(from) ? anvil_build_trunc(ctx, xi, to, "yi")
                        : sign                                       ? anvil_build_sext(ctx, xi, to, "yi")
                                                                     : anvil_build_zext(ctx, xi, to, "yi");
    anvil_build_store(ctx, yi, bench_elem(b, to, y, index));
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}

bool bench_build_widen(bench_t *b)
{
    return build_map(b, "kwiden_s8", b->i8, b->i32, true) && build_map(b, "kwiden_u16", b->u16, b->i32, false) &&
           build_map(b, "kwiden_s32", b->i32, b->i64, true) && build_map(b, "kwiden_u8", b->u8, b->u16, false);
}

bool bench_build_narrow(bench_t *b)
{
    return build_map(b, "knarrow_32to8", b->i32, b->i8, false) && build_map(b, "knarrow_32to16", b->i32, b->i16, false) &&
           build_map(b, "knarrow_16to8", b->u16, b->u8, false) && build_map(b, "knarrow_64to32", b->i64, b->i32, false);
}
