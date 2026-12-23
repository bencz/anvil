/* struct S { int32_t n; float scale; };
 * void kscaled(struct S *s, float *f):
 *     for (i = 0; i < s->n; i++) f[i] = s->scale * i;
 * The accesses carry C's alias classes (an int field, a float field and
 * float elements), as a front end with strict aliasing tags them: the
 * stores to f cannot change s's fields, so both are read once. */
#include "../kit.h"

bool bench_build_scaled(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_alias_class_t *root = anvil_alias_class_create(ctx, NULL, "c.object");
    anvil_memory_access_t int_access = { .alias_class = anvil_alias_class_create(ctx, root, "int32") };
    anvil_memory_access_t float_access = { .alias_class = anvil_alias_class_create(ctx, root, "float32") };
    anvil_type_t *fields[] = { b->i32, b->f32 };
    anvil_type_t *record = anvil_type_struct(ctx, "scaled.S", fields, 2);
    anvil_type_t *params[] = { anvil_type_ptr(ctx, record), anvil_type_ptr(ctx, b->f32) };
    anvil_func_t *fn = bench_func(b, "kscaled", NULL, params, 2);
    if (!root || !int_access.alias_class || !float_access.alias_class || !record || !fn)
        return false;
    anvil_func_set_fp_vectorization(fn, true);
    anvil_value_t *s = bench_param(fn, 0), *f = bench_param(fn, 1);

    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->i32, anvil_const_i32(ctx, 0));
    anvil_value_t *n = anvil_build_load_ex(ctx, b->i32, anvil_build_struct_gep(ctx, record, s, 0, "n_at"), &int_access, "n");
    bench_loop_test(&loop, anvil_build_cmp_lt(ctx, i, n, "more"));
    anvil_value_t *scale = anvil_build_load_ex(ctx, b->f32, anvil_build_struct_gep(ctx, record, s, 1, "scale_at"), &float_access, "scale");
    anvil_value_t *product = anvil_build_fmul(ctx, scale, anvil_build_sitofp(ctx, i, b->f32, "fi"), "product");
    anvil_build_store_ex(ctx, product, bench_elem(b, b->f32, f, bench_to_index(b, i, b->index, true)), &float_access);
    anvil_value_t *next[] = { bench_nw(anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i1")) };
    bench_loop_close(&loop, next);
    return anvil_build_ret_void(ctx);
}
