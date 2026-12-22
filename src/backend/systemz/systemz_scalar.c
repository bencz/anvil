/* SystemZ scalar operations as data: the cost hook, MIR legality and the
 * printer read this table, for the 64-bit variant only (ESA/390 and S/370
 * have none of these instructions).  RLL/RLLG (rotate left single
 * logical) and the byte-reversing loads, stores and register loads exist
 * on every z/Architecture processor; the other rows name their facility. */
#include "systemz_internal.h"

#define INT ANVIL_VECTOR_LANES_INT
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE

static const anvil_vector_isa_t systemz_scalar_isa[] = {
    {ANVIL_OP_ROTL, 32, INT, S, 0, 1, "RLL", 0},
    {ANVIL_OP_ROTL, 64, INT, S, 0, 1, "RLLG", 0},
    /* FLOGR (extended-immediate facility) finds the leftmost one of 64
     * bits into the even register of R0:R1 (64 for zero); a word's count
     * is the zero-extended word's less 32 (ir_lower_bits.c).  POPCNT
     * counts each byte's ones; with the miscellaneous-instruction-
     * extensions facility 3 its M3 bit 8 sums them (hlasm.c). */
    {ANVIL_OP_CTLZ, 64, INT, S, ANVIL_FEATURE_ZARCH_EIMM, 2, "FLOGR", 0},
    {ANVIL_OP_CTPOP, 32, INT, S, ANVIL_FEATURE_ZARCH_MISCEXT3, 2, "POPCNT", 0},
    {ANVIL_OP_CTPOP, 64, INT, S, ANVIL_FEATURE_ZARCH_MISCEXT3, 1, "POPCNT", 0},
    {ANVIL_OP_CTPOP, 32, INT, S, ANVIL_FEATURE_ZARCH_POPCOUNT, 8, "POPCNT", 0},
    {ANVIL_OP_CTPOP, 64, INT, S, ANVIL_FEATURE_ZARCH_POPCOUNT, 8, "POPCNT", 0},
    {ANVIL_OP_BSWAP, 32, INT, S, 0, 1, "LRVR", 0},
    {ANVIL_OP_BSWAP, 64, INT, S, 0, 1, "LRVGR", 0},
    {ANVIL_OP_BSWAP, 32, INT, LD, 0, 1, "LRV", 0},
    {ANVIL_OP_BSWAP, 64, INT, LD, 0, 1, "LRVG", 0},
    {ANVIL_OP_BSWAP, 32, INT, ST, 0, 1, "STRV", 0},
    {ANVIL_OP_BSWAP, 64, INT, ST, 0, 1, "STRVG", 0},
};

const anvil_vector_isa_t *systemz_scalar_table(const anvil_mainframe_target_desc_t *desc, size_t *count)
{
    *count = desc && desc->has_64bit_gprs ? sizeof(systemz_scalar_isa) / sizeof(systemz_scalar_isa[0]) : 0;
    return systemz_scalar_isa;
}

unsigned anvil_zarch_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_scalar_table(anvil_mainframe_get_target_desc(ANVIL_MAINFRAME_VARIANT_ZARCH), &count);
    return anvil_vector_isa_cost(table, count, be->ctx, operation, type, shape);
}
