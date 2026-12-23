/* int64_t kidioms(int32_t *a, uint8_t *text, int32_t n):
 *     for (i = 0; i < n; i++) a[i] = 0;
 *     for (i = 0; i < n; i++) text[i] = ' ';
 *     for (i = n - 1; i > 0; i--) a[i] = a[i - 1];
 *     a[0] = n;
 *     for (i = 0; i < n - 1; i++) a[i] = a[i + 1];
 *     return a[0] + a[n / 2] + text[n - 1];
 * Loops that fill and shift arrays one element per pass, which loop idiom
 * recognition makes block fills and moves. */
#include "../kit.h"

/* for (i = 0; i < n; i++) base[i] = value */
static void fill(bench_t *b, anvil_func_t *fn, anvil_type_t *elem, anvil_value_t *base, anvil_value_t *value, anvil_value_t *n, const char *name)
{
    anvil_ctx_t *ctx = b->ctx;
    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, name);
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_build_store(ctx, value, bench_elem(b, elem, base, bench_to_index(b, i, b->index, true)));
    anvil_value_t *next[] = {bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1"))};
    bench_loop_close(&loop, next);
}

bool bench_build_idioms(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *words = anvil_type_ptr(ctx, b->i32), *bytes = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *params[] = {words, bytes, b->i32};
    anvil_func_t *fn = bench_func(b, "kidioms", b->i64, params, 3);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *text = bench_param(fn, 1), *n = bench_param(fn, 2);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    fill(b, fn, b->i32, a, anvil_const_i32(ctx, 0), n, "clear");
    fill(b, fn, b->u8, text, anvil_const_u8(ctx, ' '), n, "blank");

    /* for (i = n - 1; i > 0; i--) a[i] = a[i - 1] */
    bench_loop_t up;
    anvil_value_t *last = bench_nw(anvil_build_sub(ctx, n, one, "last"));
    bench_loop_open(b, &up, fn, "up");
    anvil_value_t *i = bench_loop_carry(&up, b->i32, last);
    bench_loop_test(&up, anvil_build_cmp_gt(ctx, i, anvil_const_i32(ctx, 0), "more"));
    anvil_value_t *below = bench_nw(anvil_build_sub(ctx, i, one, "below"));
    anvil_value_t *moved = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, bench_to_index(b, below, b->index, true)), "moved");
    anvil_build_store(ctx, moved, bench_elem(b, b->i32, a, bench_to_index(b, i, b->index, true)));
    anvil_value_t *up_next[] = {below};
    bench_loop_close(&up, up_next);
    anvil_build_store(ctx, n, a);

    /* for (i = 0; i < n - 1; i++) a[i] = a[i + 1] */
    bench_loop_t down;
    bench_loop_open(b, &down, fn, "down");
    anvil_value_t *j = bench_loop_carry(&down, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&down, anvil_build_cmp_lt(ctx, j, last, "more"));
    anvil_value_t *above = bench_nw(anvil_build_add(ctx, j, one, "above"));
    anvil_value_t *shifted = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, bench_to_index(b, above, b->index, true)), "shifted");
    anvil_build_store(ctx, shifted, bench_elem(b, b->i32, a, bench_to_index(b, j, b->index, true)));
    anvil_value_t *down_next[] = {above};
    bench_loop_close(&down, down_next);

    anvil_value_t *half = anvil_build_sdiv(ctx, n, anvil_const_i32(ctx, 2), "half");
    anvil_value_t *first = anvil_build_sext(ctx, anvil_build_load(ctx, b->i32, a, "first"), b->i64, "first64");
    anvil_value_t *middle = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, bench_to_index(b, half, b->index, true)), "middle");
    anvil_value_t *end = anvil_build_load(ctx, b->u8, bench_elem(b, b->u8, text, bench_to_index(b, last, b->index, true)), "end");
    anvil_value_t *sum = anvil_build_add(ctx, first, anvil_build_sext(ctx, middle, b->i64, "middle64"), "sum");
    sum = anvil_build_add(ctx, sum, anvil_build_zext(ctx, end, b->i64, "end64"), "total");
    return anvil_build_ret(ctx, sum);
}
