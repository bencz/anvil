/* int32_t krepair(int32_t x);   (the driver's: it counts its calls)
 * int64_t krare(const int32_t *a, size_t n):
 *     int64_t sum = 0;
 *     for (i = 0; i < n; i++) { int32_t x = a[i]; if (x < 0) x = krepair(x); sum += x; }
 *     return sum;
 * The call is on a cold path: the loop around it counts like any other
 * (on PowerPC in CTR, kept across the call). */
#include "../kit.h"

bool bench_build_rare(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *repair_params[] = { b->i32 };
    anvil_func_t *repair = anvil_func_declare(b->mod, "krepair", anvil_type_func(ctx, b->i32, repair_params, 1, false));
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->uindex };
    anvil_func_t *fn = bench_func(b, "krare", b->i64, params, 2);
    if (!repair || !fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *n = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, a, i), "x");
    anvil_block_t *body = loop.body;
    anvil_block_t *cold = anvil_block_create(fn, "repair"), *join = anvil_block_create(fn, "join");
    anvil_block_set_cold(cold, true);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 0), "negative"), cold, join);
    anvil_set_insert_point(ctx, cold);
    anvil_value_t *args[] = { x };
    anvil_value_t *repaired = bench_call(b, repair, args, 1);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *value = anvil_build_phi(ctx, b->i32, "value");
    anvil_phi_add_incoming(value, x, body);
    anvil_phi_add_incoming(value, repaired, cold);
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"),
                              bench_nw(anvil_build_add(ctx, sum, anvil_build_sext(ctx, value, b->i64, "wide"), "sum1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, sum);
}
