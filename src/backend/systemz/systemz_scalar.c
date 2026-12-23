/* SystemZ scalar operations as data: the cost hook, MIR legality and the
 * printer read these tables.  A multiply writes the even and odd registers
 * of a pair (the printer's R0 and R1), the high half in the even one.  MR,
 * the signed word multiply, exists on every model, the only row of a 31-bit
 * variant (ESA/390 and S/370 have none of the others); RLL/RLLG (rotate left
 * single logical), the logical multiplies MLR/MLGR and the byte-reversing
 * loads, stores and register loads arrived with z/Architecture; a signed
 * 64-bit high half takes MGRK (miscellaneous-instruction extensions 2, z14);
 * the other rows name their facility. */
#include "systemz_internal.h"

#define INT ANVIL_VECTOR_LANES_INT
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE
#define PLAIN ANVIL_VECTOR_FORM_PLAIN
#define PAIR SYSTEMZ_FORM_HIGH_PAIR
#define SYSTEMZ_MR_ROW {ANVIL_OP_SMULH, 32, INT, S, 0, 3, "MR", 0, PAIR}

static const anvil_vector_isa_t systemz_31bit_scalar_isa[] = {
    SYSTEMZ_MR_ROW,
};

static const anvil_vector_isa_t systemz_zarch_scalar_isa[] = {
    SYSTEMZ_MR_ROW,
    {ANVIL_OP_ROTL, 32, INT, S, 0, 1, "RLL", 0, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, S, 0, 1, "RLLG", 0, PLAIN},
    {ANVIL_OP_UMULH, 32, INT, S, 0, 3, "MLR", 0, PAIR},
    {ANVIL_OP_UMULH, 64, INT, S, 0, 3, "MLGR", 0, PAIR},
    {ANVIL_OP_SMULH, 64, INT, S, ANVIL_FEATURE_ZARCH_MISCEXT2, 3, "MGRK", 0, SYSTEMZ_FORM_HIGH_DISTINCT},
    /* FLOGR (extended-immediate facility) finds the leftmost one of 64
     * bits into the even register of R0:R1 (64 for zero); a word's count
     * is the zero-extended word's less 32 (ir_lower_bits.c).  POPCNT
     * counts each byte's ones; with the miscellaneous-instruction-
     * extensions facility 3 its M3 bit 8 sums them (hlasm.c). */
    {ANVIL_OP_CTLZ, 64, INT, S, ANVIL_FEATURE_ZARCH_EIMM, 2, "FLOGR", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, ANVIL_FEATURE_ZARCH_MISCEXT3, 2, "POPCNT", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, ANVIL_FEATURE_ZARCH_MISCEXT3, 1, "POPCNT", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, ANVIL_FEATURE_ZARCH_POPCOUNT, 8, "POPCNT", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, ANVIL_FEATURE_ZARCH_POPCOUNT, 8, "POPCNT", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, 0, 1, "LRVR", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, S, 0, 1, "LRVGR", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, LD, 0, 1, "LRV", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, LD, 0, 1, "LRVG", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, ST, 0, 1, "STRV", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, ST, 0, 1, "STRVG", 0, PLAIN},
};

const anvil_vector_isa_t *systemz_scalar_table(const anvil_mainframe_target_desc_t *desc, size_t *count)
{
    if (!desc) {
        *count = 0;
        return NULL;
    }
    if (desc->has_64bit_gprs) {
        *count = sizeof(systemz_zarch_scalar_isa) / sizeof(systemz_zarch_scalar_isa[0]);
        return systemz_zarch_scalar_isa;
    }
    *count = sizeof(systemz_31bit_scalar_isa) / sizeof(systemz_31bit_scalar_isa[0]);
    return systemz_31bit_scalar_isa;
}
