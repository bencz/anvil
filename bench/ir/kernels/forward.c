/* uint32_t kforward(uint32_t n, uint32_t seed): even(n, seed, 1, 2, ..., 10)  with two static handlers of twelve
 * uint32_t parameters (n, h, a, b, c, d, e, f, g, i, j, k) calling each other in return position:
 *     even:  n == 0: h ^ a;  else odd(n - 1, h * 3 + a, a, b, ..., k)
 *     odd:   n == 0: h ^ b;  else even(n - 1, (h ^ b) + (h >> 7), a, b, ..., k)
 * An interpreter's handlers passing on the state they do not touch: every parameter but n and h goes on unchanged,
 * those on the stack (most of them on i386, the last six on x86-64, the last four elsewhere) in their own slots. */
#include "../kit.h"

enum { HANDLERS = 2, PARAMS = 12 };

bool bench_build_forward(bench_t *b)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *params[PARAMS];
    for (size_t i = 0; i < PARAMS; i++)
        params[i] = b->u32;
    anvil_type_t *type = anvil_type_func(ctx, b->u32, params, PARAMS, false);
    static const char *const names[HANDLERS] = { "even", "odd" };
    anvil_func_t *handlers[HANDLERS];
    for (int i = 0; i < HANDLERS; i++)
        if (!type || !(handlers[i] = anvil_func_create(b->mod, names[i], type, ANVIL_LINK_INTERNAL)))
            return false;
    bool ok = true;
    for (int i = 0; i < HANDLERS; i++) {
        anvil_func_t *fn = handlers[i];
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *n = bench_param(fn, 0), *h = bench_param(fn, 1), *a = bench_param(fn, 2), *bb = bench_param(fn, 3);
        anvil_block_t *done = anvil_block_create(fn, "done"), *step = anvil_block_create(fn, "step");
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, n, anvil_const_u32(ctx, 0), "last"), done, step);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_build_xor(ctx, h, i == 0 ? a : bb, "result"));
        anvil_set_insert_point(ctx, step);
        anvil_value_t *args[PARAMS];
        for (size_t p = 0; p < PARAMS; p++)
            args[p] = bench_param(fn, p);
        args[0] = anvil_build_sub(ctx, n, anvil_const_u32(ctx, 1), "left");
        if (i == 0)
            args[1] = anvil_build_add(ctx, anvil_build_mul(ctx, h, anvil_const_u32(ctx, 3), "tripled"), a, "mixed");
        else
            args[1] = anvil_build_add(ctx, anvil_build_xor(ctx, h, bb, "with"), anvil_build_shr(ctx, h, anvil_const_u32(ctx, 7), "high"), "mixed");
        anvil_value_t *result = bench_call(b, handlers[1 - i], args, PARAMS);
        ok &= result && anvil_build_ret(ctx, result);
    }
    anvil_type_t *entry_params[] = { b->u32, b->u32 };
    anvil_func_t *fn = bench_func(b, "kforward", b->u32, entry_params, 2);
    if (!fn || !ok)
        return false;
    anvil_value_t *args[PARAMS] = { bench_param(fn, 0), bench_param(fn, 1) };
    for (size_t p = 2; p < PARAMS; p++)
        args[p] = anvil_const_u32(ctx, (uint32_t)p - 1);
    anvil_value_t *result = bench_call(b, handlers[0], args, PARAMS);
    return result && anvil_build_ret(ctx, result);
}
