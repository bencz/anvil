/* int32_t kblocks(uint8_t *dst, const uint8_t *src, size_t n):
 *     memcpy(dst, src, 24); memset(dst + 24, 0, 40);
 *     memcpy(dst + 64, src, n); memset(dst + 64 + n, 0x20, 16);
 *     return memcmp(dst + 64, src + 1, n);
 * Block memory operations of small constant sizes (straight code) and of
 * sizes known only when they run (loops, or the routine where one is
 * registered; none is here); the driver gives sizes from 1 to 4096. */
#include "../kit.h"

bool bench_build_blocks(bench_t *b)
{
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
