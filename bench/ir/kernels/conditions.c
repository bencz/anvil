/* A correctness kernel: every condition read as a select of 32- and 64-bit
 * values, a stored 0/1 and a branch, on the readers of one compare:
 *   uint64_t kfcmp64(const double *a, const double *b, size_t n, uint8_t *flags)
 *   uint64_t kfcmp32(const float *a, const float *b, size_t n, uint8_t *flags)
 *       the 16 floating-point predicates of each pair (unordered ones on NaN);
 *   uint64_t kicmp64(const int64_t *a, const int64_t *b, size_t n, uint8_t *flags)
 *   uint64_t kicmp32(const int32_t *a, const int32_t *b, size_t n, uint8_t *flags)
 *       the 10 integer compares;
 *   uint64_t kandtest(const uint64_t *a, size_t n, uint8_t *flags)
 *       x & c == 0 and != 0 of x truncated to 8, 16, 32 and 64 bits (the
 *       bits above the width left in the register).
 * Per compare c, in order (h: the running hash, i: the index, k: the
 * compare's number, from 0):
 *   h = h * 31 + (uint32_t)(c ? k + 1 : (uint32_t)i) + (c ? i : -(k + 1));
 *   flags[i * count + k] = c;
 *   if (c) h ^= k + 1; */
#include "../kit.h"

/* Compares per element: every FCMP predicate, every integer compare. */
enum { FP_PREDICATES = 16, INT_COMPARES = 10 };

/* The readers of `c`, compare number `k` of `count` at element `i` (`j`:
 * the same in 64 bits): returns the next hash, the insertion point moved
 * to the join. */
static anvil_value_t *read_condition(bench_t *b, anvil_func_t *fn, anvil_value_t *c, int k, int count, anvil_value_t *i, anvil_value_t *j,
                                     anvil_value_t *h, anvil_value_t *flags)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_value_t *j32 = anvil_build_trunc(ctx, j, b->i32, "j32");
    anvil_value_t *narrow = anvil_build_select(ctx, c, anvil_const_i32(ctx, k + 1), j32, "narrow");
    anvil_value_t *wide = anvil_build_select(ctx, c, j, anvil_const_i64(ctx, -(k + 1)), "wide");
    anvil_value_t *slot = anvil_build_add(ctx, anvil_build_mul(ctx, i, bench_index_const(b, b->uindex, count), "row"), bench_index_const(b, b->uindex, k),
                                          "slot");
    anvil_build_store(ctx, anvil_build_zext(ctx, c, b->u8, "flag"), bench_elem(b, b->u8, flags, slot));
    anvil_value_t *mixed = anvil_build_mul(ctx, h, anvil_const_i64(ctx, 31), "mixed");
    mixed = anvil_build_add(ctx, mixed, anvil_build_zext(ctx, narrow, b->i64, "narrow64"), "mixed1");
    mixed = anvil_build_add(ctx, mixed, wide, "mixed2");
    anvil_block_t *from = anvil_get_insert_block(ctx);
    anvil_block_t *taken = anvil_block_create(fn, "taken"), *join = anvil_block_create(fn, "join");
    anvil_build_br_cond(ctx, c, taken, join);
    anvil_set_insert_point(ctx, taken);
    anvil_value_t *flipped = anvil_build_xor(ctx, mixed, anvil_const_i64(ctx, k + 1), "flipped");
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_value_t *next = anvil_build_phi(ctx, b->i64, "h");
    anvil_phi_add_incoming(next, mixed, from);
    anvil_phi_add_incoming(next, flipped, taken);
    return next;
}

typedef anvil_value_t *(*compare_fn)(bench_t *b, int k, anvil_value_t *x, anvil_value_t *y);

/* A kernel looping over n elements of a and b (`elem`; `pair` false: a
 * alone) with `count` compares each. */
static bool build_kernel(bench_t *b, const char *name, anvil_type_t *elem, bool pair, int count, compare_fn compare)
{
    anvil_ctx_t *ctx = b->ctx;
    anvil_type_t *elem_ptr = anvil_type_ptr(ctx, elem), *flags_ptr = anvil_type_ptr(ctx, b->u8);
    anvil_type_t *pair_params[] = { elem_ptr, elem_ptr, b->uindex, flags_ptr }, *single_params[] = { elem_ptr, b->uindex, flags_ptr };
    anvil_func_t *fn = bench_func(b, name, b->i64, pair ? pair_params : single_params, pair ? 4 : 3);
    if (!fn)
        return false;
    anvil_value_t *a = bench_param(fn, 0), *bv = pair ? bench_param(fn, 1) : NULL, *n = bench_param(fn, pair ? 2 : 1), *flags = bench_param(fn, pair ? 3 : 2);
    bench_loop_t loop;
    bench_loop_open(b, &loop, fn, "elements");
    anvil_value_t *i = bench_loop_carry(&loop, b->uindex, bench_index_const(b, b->uindex, 0));
    anvil_value_t *j = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    anvil_value_t *h = bench_loop_carry(&loop, b->i64, anvil_const_i64(ctx, 0));
    bench_loop_test(&loop, anvil_build_cmp_ult(ctx, i, n, "more"));
    anvil_value_t *x = anvil_build_load(ctx, elem, bench_elem(b, elem, a, i), "x");
    anvil_value_t *y = pair ? anvil_build_load(ctx, elem, bench_elem(b, elem, bv, i), "y") : NULL;
    for (int k = 0; k < count; k++)
        h = read_condition(b, fn, compare(b, k, x, y), k, count, i, j, h, flags);
    anvil_value_t *next[] = { anvil_build_add(ctx, i, bench_index_const(b, b->uindex, 1), "i1"), anvil_build_add(ctx, j, anvil_const_i64(ctx, 1), "j1"), h };
    bench_loop_close(&loop, next);
    return anvil_build_ret(ctx, loop.carried[2]);
}

static anvil_value_t *fp_compare(bench_t *b, int k, anvil_value_t *x, anvil_value_t *y)
{
    return anvil_build_fcmp(b->ctx, (anvil_fcmp_pred_t)(ANVIL_FCMP_FALSE + k), x, y, "c");
}

/* eq ne lt le gt ge, then the unsigned lt le gt ge (on the bits of the
 * signed operands). */
static anvil_value_t *int_compare(bench_t *b, int k, anvil_value_t *x, anvil_value_t *y)
{
    anvil_value_t *(*const builds[])(anvil_ctx_t *, anvil_value_t *, anvil_value_t *, const char *) = {
        anvil_build_cmp_eq, anvil_build_cmp_ne, anvil_build_cmp_lt, anvil_build_cmp_le, anvil_build_cmp_gt,
        anvil_build_cmp_ge, anvil_build_cmp_ult, anvil_build_cmp_ule, anvil_build_cmp_ugt, anvil_build_cmp_uge,
    };
    enum { FIRST_UNSIGNED = 6 };
    if (k >= FIRST_UNSIGNED) {
        anvil_type_t *type = anvil_type_size(anvil_value_get_type(x)) == 8 ? anvil_type_u64(b->ctx) : b->u32;
        x = anvil_build_bitcast(b->ctx, x, type, "ux");
        y = anvil_build_bitcast(b->ctx, y, type, "uy");
    }
    return builds[k](b->ctx, x, y, "c");
}

/* Masks tested per width: two each of 8, 16, 32 and 64 bits. */
static const struct {
    unsigned bits;
    uint64_t mask;
} and_tests[] = {
    {8, 0x01}, {8, 0x80}, {16, 0x8000}, {16, 0x0FF0}, {32, 0x80000000u}, {32, 0x00010001u}, {64, UINT64_C(0x8000000000000000)}, {64, UINT64_C(0xFFFF00000000)},
};
enum { AND_MASKS = sizeof(and_tests) / sizeof(and_tests[0]) };

/* x & mask == 0 for even k, != 0 for odd k, of each test in turn. */
static anvil_value_t *and_compare(bench_t *b, int k, anvil_value_t *x, anvil_value_t *y)
{
    (void)y;
    anvil_ctx_t *ctx = b->ctx;
    unsigned bits = and_tests[k / 2].bits;
    uint64_t mask = and_tests[k / 2].mask;
    anvil_type_t *type = bits == 8 ? b->i8 : bits == 16 ? anvil_type_i16(ctx) : bits == 32 ? b->i32 : b->i64;
    anvil_value_t *narrow = bits == 64 ? x : anvil_build_trunc(ctx, x, type, "narrow");
    anvil_value_t *constant = bits == 8 ? anvil_const_i8(ctx, (int8_t)mask) : bits == 16 ? anvil_const_i16(ctx, (int16_t)mask)
                            : bits == 32 ? anvil_const_i32(ctx, (int32_t)mask) : anvil_const_i64(ctx, (int64_t)mask);
    anvil_value_t *zero = bits == 8 ? anvil_const_i8(ctx, 0) : bits == 16 ? anvil_const_i16(ctx, 0) : bits == 32 ? anvil_const_i32(ctx, 0) : anvil_const_i64(ctx, 0);
    anvil_value_t *masked = anvil_build_and(ctx, narrow, constant, "masked");
    return k % 2 ? anvil_build_cmp_ne(ctx, masked, zero, "c") : anvil_build_cmp_eq(ctx, masked, zero, "c");
}

bool bench_build_conditions(bench_t *b)
{
    return build_kernel(b, "kfcmp64", b->f64, true, FP_PREDICATES, fp_compare) &&
           build_kernel(b, "kfcmp32", anvil_type_f32(b->ctx), true, FP_PREDICATES, fp_compare) &&
           build_kernel(b, "kicmp64", b->i64, true, INT_COMPARES, int_compare) && build_kernel(b, "kicmp32", b->i32, true, INT_COMPARES, int_compare) &&
           build_kernel(b, "kandtest", b->i64, false, 2 * AND_MASKS, and_compare);
}
