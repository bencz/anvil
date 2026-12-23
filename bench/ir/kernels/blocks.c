/* int32_t kblocks(uint8_t *dst, const uint8_t *src, size_t n):
 *     memcpy(dst, src, 24); memset(dst + 24, 0, 40);
 *     memcpy(dst + 64, src, n); memset(dst + 64 + n, 0x20, 16);
 *     return memcmp(dst + 64, src + 1, n);
 * Block memory operations of small constant sizes (straight code) and of
 * sizes known only when they run; the driver gives sizes from 1 to 4096.
 * `blocks` registers the C library's routines, which the reference calls
 * for the run-time sizes; `blocks_inline` registers none, so the lowering
 * makes loops of them. */
#include "../kit.h"

static bool build(bench_t *b, bool routines)
{
    static const struct {
        anvil_op_t op;
        const char *name;
    } library[] = {
        {ANVIL_OP_MEM_COPY, "memcpy"}, {ANVIL_OP_MEM_FILL, "memset"}, {ANVIL_OP_MEM_COMPARE, "memcmp"},
    };
    for (size_t i = 0; routines && i < sizeof library / sizeof library[0]; i++)
        if (!anvil_module_set_mem_routine(b->mod, library[i].op, library[i].name))
            return false;
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *bytes = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *params[] = {bytes, bytes, b->uindex};
    anvil_func_t *fn = bench_func(b, "kblocks", b->i32, params, 3);
    if (!fn)
        return false;
    anvil_value_t *dst = bench_param(fn, 0), *src = bench_param(fn, 1), *n = bench_param(fn, 2);
    anvil_value_t *body = bench_elem(b, b->u8, dst, bench_index_const(b, b->uindex, 64));
    anvil_value_t *tail = bench_elem(b, b->u8, body, n);
    anvil_value_t *next = bench_elem(b, b->u8, src, bench_index_const(b, b->uindex, 1));
    anvil_value_t *order = NULL;
    bool built = anvil_build_mem_copy(ctx, dst, src, bench_index_const(b, b->uindex, 24), NULL) &&
                 anvil_build_mem_fill(ctx, bench_elem(b, b->u8, dst, bench_index_const(b, b->uindex, 24)), anvil_const_u8(ctx, 0),
                                      bench_index_const(b, b->uindex, 40), NULL) &&
                 anvil_build_mem_copy(ctx, body, src, n, NULL) &&
                 anvil_build_mem_fill(ctx, tail, anvil_const_u8(ctx, 0x20), bench_index_const(b, b->uindex, 16), NULL) &&
                 (order = anvil_build_mem_compare(ctx, body, next, n, NULL, "order")) != NULL;
    return built && anvil_build_ret(ctx, order);
}

bool bench_build_blocks(bench_t *b)
{
    return build(b, true);
}

bool bench_build_blocks_inline(bench_t *b)
{
    return build(b, false);
}
