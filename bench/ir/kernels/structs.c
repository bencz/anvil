/* typedef struct { int32_t key, count; double weight; int64_t stamp; } rec_t;
 * int64_t kstructs(rec_t *out, const rec_t *in, int32_t n):
 *     int64_t sum = 0;
 *     for (i = 0; i < n; i++) {
 *         rec_t r; memcpy(&r, &in[i], sizeof r);
 *         r.count += 1; r.stamp += r.key; r.weight = r.weight * 0.5 + 1.0;
 *         memcpy(&out[i], &r, sizeof r);
 *         sum += r.stamp;
 *     }
 *     rec_t z; memset(&z, 0, sizeof z); z.key = n; memcpy(&out[n], &z, sizeof z);
 *     return sum;
 * Records copied through local structs by block copies and a fill, which
 * SROA splits into the fields. */
#include "../kit.h"

bool bench_build_structs(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *fields[] = {b->i32, b->i32, b->f64, b->i64};
    anvil_type_t *rec = anvil_type_struct(ctx, "rec", fields, 4);
    anvil_type_t *records = anvil_type_ptr(ctx, rec), *bytes = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *params[] = {records, records, b->i32};
    anvil_func_t *fn = bench_func(b, "kstructs", b->i64, params, 3);
    if (!fn || !rec)
        return false;
    anvil_value_t *out = bench_param(fn, 0), *in = bench_param(fn, 1), *n = bench_param(fn, 2);
    anvil_value_t *r = anvil_build_alloca(ctx, rec, "r"), *z = anvil_build_alloca(ctx, rec, "z");
    anvil_value_t *r_bytes = anvil_build_bitcast(ctx, r, bytes, "r.bytes"), *z_bytes = anvil_build_bitcast(ctx, z, bytes, "z.bytes");
    anvil_value_t *size = bench_index_const(b, b->uindex, (int64_t)anvil_type_size(rec));

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "records");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *sum = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *index = bench_to_index(b, i, b->index, true);
    anvil_value_t *source = anvil_build_bitcast(ctx, bench_elem(b, rec, in, index), bytes, "source");
    anvil_value_t *target = anvil_build_bitcast(ctx, bench_elem(b, rec, out, index), bytes, "target");
    if (!anvil_build_mem_copy(ctx, r_bytes, source, size, NULL))
        return false;
    anvil_value_t *key_at = anvil_build_struct_gep(ctx, rec, r, 0, "key.at"), *count_at = anvil_build_struct_gep(ctx, rec, r, 1, "count.at");
    anvil_value_t *weight_at = anvil_build_struct_gep(ctx, rec, r, 2, "weight.at"), *stamp_at = anvil_build_struct_gep(ctx, rec, r, 3, "stamp.at");
    anvil_value_t *count = anvil_build_load(ctx, b->i32, count_at, "count");
    anvil_build_store(ctx, bench_nw(anvil_build_add(ctx, count, anvil_const_i32(ctx, 1), "count1")), count_at);
    anvil_value_t *key = anvil_build_sext(ctx, anvil_build_load(ctx, b->i32, key_at, "key"), b->i64, "key64");
    anvil_value_t *stamp = bench_nw(anvil_build_add(ctx, anvil_build_load(ctx, b->i64, stamp_at, "stamp"), key, "stamp1"));
    anvil_build_store(ctx, stamp, stamp_at);
    anvil_value_t *weight = anvil_build_fmul(ctx, anvil_build_load(ctx, b->f64, weight_at, "weight"), anvil_const_f64(ctx, 0.5), "half");
    anvil_build_store(ctx, anvil_build_fadd(ctx, weight, anvil_const_f64(ctx, 1.0), "weight1"), weight_at);
    if (!anvil_build_mem_copy(ctx, target, r_bytes, size, NULL))
        return false;
    anvil_value_t *next[] = {bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")), bench_nw(anvil_build_add(ctx, sum, stamp, "sum1"))};
    bench_loop_close(&loop, next);

    anvil_value_t *last = anvil_build_bitcast(ctx, bench_elem(b, rec, out, bench_to_index(b, n, b->index, true)), bytes, "last");
    bool built = anvil_build_mem_fill(ctx, z_bytes, anvil_const_u8(ctx, 0), size, NULL) &&
                 anvil_build_store(ctx, n, anvil_build_struct_gep(ctx, rec, z, 0, "z.key")) && anvil_build_mem_copy(ctx, last, z_bytes, size, NULL);
    return built && anvil_build_ret(ctx, sum);
}
