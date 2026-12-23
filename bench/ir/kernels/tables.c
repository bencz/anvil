/* int32_t ktables(const int32_t *data, int32_t n):
 *     sum = 0;
 *     for (i = 0; i < n; i++) {
 *         int32_t t[8] = {3, 1, 4, 1, 5, 9, 2, 6};
 *         v = data[i];
 *         ktables_status = 1;
 *         if (v & 8) { sum += v * 3; ktables_hits++; } else sum -= v;
 *         ktables_status = 0;
 *         sum += t[v & 7];
 *     }
 *     return sum;  (wrapping)
 * The table is zeroed, then each element stored, as a C front end
 * initializes it; the zeros and the first status store are overwritten
 * before anything reads them, the status across the branch, which the
 * store in one arm keeps from becoming a select. */
#include "../kit.h"

bool bench_build_tables(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    static const int32_t values[] = { 3, 1, 4, 1, 5, 9, 2, 6 };
    enum { TABLE_SIZE = sizeof(values) / sizeof(values[0]) };
    anvil_value_t *status = anvil_module_add_global(b->mod, "ktables_status", b->i32, ANVIL_LINK_EXTERNAL);
    anvil_value_t *hits = anvil_module_add_global(b->mod, "ktables_hits", b->i32, ANVIL_LINK_EXTERNAL);
    if (!status || !hits || !anvil_global_set_initializer(status, anvil_const_i32(ctx, 0)) || !anvil_global_set_initializer(hits, anvil_const_i32(ctx, 0)))
        return false;
    anvil_type_t *params[] = { anvil_type_ptr(ctx, b->i32), b->i32 };
    anvil_func_t *fn = bench_func(b, "ktables", b->i32, params, 2);
    if (!fn)
        return false;
    anvil_value_t *data = bench_param(fn, 0), *n = bench_param(fn, 1);
    anvil_type_t *table_type = anvil_type_array(ctx, b->i32, TABLE_SIZE);
    anvil_value_t *table = anvil_build_alloca(ctx, table_type, "t");
    anvil_value_t *first = anvil_build_bitcast(ctx, table, anvil_type_ptr(ctx, b->i32), "elements");

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "items");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    for (int64_t index = 0; index < TABLE_SIZE; index++)
        anvil_build_store(ctx, anvil_const_i32(ctx, 0), bench_elem(b, b->i32, first, bench_index_const(b, b->index, index)));
    for (int64_t index = 0; index < TABLE_SIZE; index++)
        anvil_build_store(ctx, anvil_const_i32(ctx, values[index]), bench_elem(b, b->i32, first, bench_index_const(b, b->index, index)));
    anvil_value_t *v = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, data, bench_to_index(b, i, b->index, true)), "v");
    anvil_build_store(ctx, anvil_const_i32(ctx, 1), status);
    anvil_block_t *taken = anvil_block_create(fn, "taken"), *other = anvil_block_create(fn, "other"), *join = anvil_block_create(fn, "join");
    anvil_value_t *bit = anvil_build_and(ctx, v, anvil_const_i32(ctx, 8), "bit");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, bit, anvil_const_i32(ctx, 0), "set"), taken, other);
    anvil_set_insert_point(ctx, taken);
    anvil_value_t *added = anvil_build_add(ctx, sum, anvil_build_mul(ctx, v, anvil_const_i32(ctx, 3), "triple"), "added");
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, b->i32, hits, "hits"), anvil_const_i32(ctx, 1), "counted"), hits);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, other);
    anvil_value_t *taken_away = anvil_build_sub(ctx, sum, v, "taken_away");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *merged = anvil_build_phi(ctx, b->i32, "merged");
    anvil_phi_add_incoming(merged, added, taken);
    anvil_phi_add_incoming(merged, taken_away, other);
    anvil_build_store(ctx, anvil_const_i32(ctx, 0), status);
    anvil_value_t *low = bench_to_index(b, anvil_build_and(ctx, v, anvil_const_i32(ctx, TABLE_SIZE - 1), "low"), b->index, true);
    anvil_value_t *entry = anvil_build_load(ctx, b->i32, bench_elem(b, b->i32, first, low), "entry");
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), anvil_build_add(ctx, merged, entry, "sum1") };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, sum);
}
