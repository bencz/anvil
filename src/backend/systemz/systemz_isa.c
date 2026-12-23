/* SystemZ operations as data, scalar and vector: the cost hook, MIR
 * legality and the printer read this table.  A multiply writes the even and odd registers of
 * a pair (the printer's R0 and R1), the high half in the even one.  MR, the
 * signed word multiply, and LPR (load positive) are on every model; LPGR,
 * RLL/RLLG (rotate left single logical), the logical multiplies MLR/MLGR,
 * the bit counts and the byte-reversing loads, stores and register loads
 * in z/Architecture code (ANVIL_FEATURE_ZARCH_64BIT; ESA/390 and S/370 code
 * has none of them), some with a facility besides: a signed doubleword's
 * high product takes MGRK (miscellaneous-instruction extensions 2, z14),
 * and MLGR corrected by the signs before it.  S/370 and S/390 take the
 * unsigned word's high half from MR, corrected.  LPR leaves the most
 * negative value itself, as LCR does for a negation.  The BFP facility
 * (S/390 G5 on) has square roots and multiply-adds, for IEEE values only
 * (the cost hook).  The other rows name their facility.
 *
 * One rule prices the high products: every width and signedness a model can
 * form is offered, corrected or not.  Their reader is a division by a
 * constant (strength reduction weighs them against the division's price,
 * anvil_systemz_division_cost), and the divides it replaces (DR, DLR, DSGR,
 * DLGR) take 34 to 35 cycles on every model LLVM's SystemZ scheduling
 * describes (z196 to z16, llvm-mca), the longest quotient (MLGR corrected by
 * the signs, its shifts and adds) 18 and a remainder through it 29.
 * Instruction counts under qemu go the other way, a divide being one
 * instruction (doc/REVIEW.md R23). */
#include "systemz_internal.h"

#define INT ANVIL_VECTOR_LANES_INT
#define FP ANVIL_VECTOR_LANES_FP
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE
#define PLAIN ANVIL_VECTOR_FORM_PLAIN
#define PAIR SYSTEMZ_FORM_HIGH_PAIR
#define CORRECTED SYSTEMZ_FORM_HIGH_PAIR_CORRECTED
#define BFP ANVIL_FEATURE_ZARCH_BFP
#define Z64 ANVIL_FEATURE_ZARCH_64BIT
#define ANY ANVIL_VECTOR_LANES_ANY
#define L ANVIL_VECTOR_SHAPE_LANES
#define U ANVIL_VECTOR_SHAPE_UNIFORM
#define VEC ANVIL_FEATURE_ZARCH_VECTOR
#define ENH1 ANVIL_FEATURE_ZARCH_VECTOR_ENH1
#define W2 ANVIL_VECTOR_SHAPE_WIDEN2
#define W4 ANVIL_VECTOR_SHAPE_WIDEN4
#define W8 ANVIL_VECTOR_SHAPE_WIDEN8
#define V128 ANVIL_MIR_WIDTH(128)

/* A row found first wins: MLR serves an unsigned word on z/Architecture,
 * the corrected MR the models without it; MGRK a signed doubleword from the
 * z14, the corrected MLGR before it. */
static const anvil_vector_isa_t systemz_isa[] = {
    {ANVIL_OP_ABS, 32, INT, S, 0, 1, "LPR", 0, PLAIN},
    {ANVIL_OP_ABS, 64, INT, S, Z64, 1, "LPGR", 0, PLAIN},
    {ANVIL_OP_ROTL, 32, INT, S, Z64, 1, "RLL", 0, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, S, Z64, 1, "RLLG", 0, PLAIN},
    /* FLOGR (extended-immediate facility) finds the leftmost one of 64
     * bits into the even register of R0:R1 (64 for zero); a word's count
     * is the zero-extended word's less 32 (ir_lower_bits.c).  POPCNT
     * counts each byte's ones; with the miscellaneous-instruction-
     * extensions facility 3 its M3 bit 8 sums them (hlasm.c). */
    {ANVIL_OP_CTLZ, 64, INT, S, Z64 | ANVIL_FEATURE_ZARCH_EIMM, 2, "FLOGR", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, Z64 | ANVIL_FEATURE_ZARCH_MISCEXT3, 2, "POPCNT", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, Z64 | ANVIL_FEATURE_ZARCH_MISCEXT3, 1, "POPCNT", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, Z64 | ANVIL_FEATURE_ZARCH_POPCOUNT, 8, "POPCNT", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, Z64 | ANVIL_FEATURE_ZARCH_POPCOUNT, 8, "POPCNT", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, Z64, 1, "LRVR", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, S, Z64, 1, "LRVGR", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, LD, Z64, 1, "LRV", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, LD, Z64, 1, "LRVG", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, ST, Z64, 1, "STRV", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, ST, Z64, 1, "STRVG", 0, PLAIN},
    {ANVIL_OP_UMULH, 32, INT, S, Z64, 3, "MLR", 0, PAIR},
    {ANVIL_OP_UMULH, 64, INT, S, Z64, 3, "MLGR", 0, PAIR},
    {ANVIL_OP_SMULH, 64, INT, S, Z64 | ANVIL_FEATURE_ZARCH_MISCEXT2, 3, "MGRK", 0, SYSTEMZ_FORM_HIGH_DISTINCT},
    {ANVIL_OP_SMULH, 64, INT, S, Z64, 5, "MLGR", 0, CORRECTED},
    {ANVIL_OP_SMULH, 32, INT, S, 0, 3, "MR", 0, PAIR},
    {ANVIL_OP_UMULH, 32, INT, S, 0, 11, "MR", 0, CORRECTED},
    {ANVIL_OP_FMA, 32, FP, S, BFP, 1, "MAEBR", 0, PLAIN},
    {ANVIL_OP_FMA, 64, FP, S, BFP, 1, "MADBR", 0, PLAIN},
    {ANVIL_OP_FSQRT, 32, FP, S, BFP, 4, "SQEBR", 0, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, S, BFP, 4, "SQDBR", 0, PLAIN},

    /* The vector facility (z13): 16-byte vectors in V0-V31, printed by
     * asm/vector.c.  VL and VST take any alignment.  The FP lanes are BFP
     * (IEEE values only: the cost hook), doublewords from the z13, words
     * from the z14. */
    {ANVIL_OP_LOAD, 0, ANY, L, VEC, 1, "VL", V128, PLAIN},
    {ANVIL_OP_STORE, 0, ANY, L, VEC, 1, "VST", V128, PLAIN},

    {ANVIL_OP_ADD, 8, INT, L, VEC, 1, "VAB", V128, PLAIN},
    {ANVIL_OP_ADD, 16, INT, L, VEC, 1, "VAH", V128, PLAIN},
    {ANVIL_OP_ADD, 32, INT, L, VEC, 1, "VAF", V128, PLAIN},
    {ANVIL_OP_ADD, 64, INT, L, VEC, 1, "VAG", V128, PLAIN},
    {ANVIL_OP_SUB, 8, INT, L, VEC, 1, "VSB", V128, PLAIN},
    {ANVIL_OP_SUB, 16, INT, L, VEC, 1, "VSH", V128, PLAIN},
    {ANVIL_OP_SUB, 32, INT, L, VEC, 1, "VSF", V128, PLAIN},
    {ANVIL_OP_SUB, 64, INT, L, VEC, 1, "VSG", V128, PLAIN},
    /* The low and high halves of the lane products (no doubleword form). */
    {ANVIL_OP_MUL, 8, INT, L, VEC, 2, "VMLB", V128, PLAIN},
    {ANVIL_OP_MUL, 16, INT, L, VEC, 2, "VMLHW", V128, PLAIN},
    {ANVIL_OP_MUL, 32, INT, L, VEC, 2, "VMLF", V128, PLAIN},
    {ANVIL_OP_UMULH, 8, INT, L, VEC, 2, "VMLHB", V128, PLAIN},
    {ANVIL_OP_UMULH, 16, INT, L, VEC, 2, "VMLHH", V128, PLAIN},
    {ANVIL_OP_UMULH, 32, INT, L, VEC, 2, "VMLHF", V128, PLAIN},
    {ANVIL_OP_SMULH, 8, INT, L, VEC, 2, "VMHB", V128, PLAIN},
    {ANVIL_OP_SMULH, 16, INT, L, VEC, 2, "VMHH", V128, PLAIN},
    {ANVIL_OP_SMULH, 32, INT, L, VEC, 2, "VMHF", V128, PLAIN},
    {ANVIL_OP_NEG, 8, INT, L, VEC, 1, "VLCB", V128, PLAIN},
    {ANVIL_OP_NEG, 16, INT, L, VEC, 1, "VLCH", V128, PLAIN},
    {ANVIL_OP_NEG, 32, INT, L, VEC, 1, "VLCF", V128, PLAIN},
    {ANVIL_OP_NEG, 64, INT, L, VEC, 1, "VLCG", V128, PLAIN},
    {ANVIL_OP_AND, 0, INT, L, VEC, 1, "VN", V128, PLAIN},
    {ANVIL_OP_OR, 0, INT, L, VEC, 1, "VO", V128, PLAIN},
    {ANVIL_OP_XOR, 0, INT, L, VEC, 1, "VX", V128, PLAIN},
    /* VNO (not or) of the operand with itself. */
    {ANVIL_OP_NOT, 0, INT, L, VEC, 1, "VNO", V128, PLAIN},
    {ANVIL_OP_CTLZ, 8, INT, L, VEC, 1, "VCLZB", V128, PLAIN},
    {ANVIL_OP_CTLZ, 16, INT, L, VEC, 1, "VCLZH", V128, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, L, VEC, 1, "VCLZF", V128, PLAIN},
    {ANVIL_OP_CTLZ, 64, INT, L, VEC, 1, "VCLZG", V128, PLAIN},
    {ANVIL_OP_CTTZ, 8, INT, L, VEC, 1, "VCTZB", V128, PLAIN},
    {ANVIL_OP_CTTZ, 16, INT, L, VEC, 1, "VCTZH", V128, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, L, VEC, 1, "VCTZF", V128, PLAIN},
    {ANVIL_OP_CTTZ, 64, INT, L, VEC, 1, "VCTZG", V128, PLAIN},

    /* Shifts and rotates by per-lane counts (VESLV...), or by one count
     * for every lane in a storage operand's address (VESL...: a
     * displacement, or a base register; the doubleword lanes' are in the
     * 64-bit tail), modulo the lane width. */
    {ANVIL_OP_SHL, 8, INT, L, VEC, 1, "VESLVB", V128, PLAIN},
    {ANVIL_OP_SHL, 16, INT, L, VEC, 1, "VESLVH", V128, PLAIN},
    {ANVIL_OP_SHL, 32, INT, L, VEC, 1, "VESLVF", V128, PLAIN},
    {ANVIL_OP_SHL, 64, INT, L, VEC, 1, "VESLVG", V128, PLAIN},
    {ANVIL_OP_SHR, 8, INT, L, VEC, 1, "VESRLVB", V128, PLAIN},
    {ANVIL_OP_SHR, 16, INT, L, VEC, 1, "VESRLVH", V128, PLAIN},
    {ANVIL_OP_SHR, 32, INT, L, VEC, 1, "VESRLVF", V128, PLAIN},
    {ANVIL_OP_SHR, 64, INT, L, VEC, 1, "VESRLVG", V128, PLAIN},
    {ANVIL_OP_SAR, 8, INT, L, VEC, 1, "VESRAVB", V128, PLAIN},
    {ANVIL_OP_SAR, 16, INT, L, VEC, 1, "VESRAVH", V128, PLAIN},
    {ANVIL_OP_SAR, 32, INT, L, VEC, 1, "VESRAVF", V128, PLAIN},
    {ANVIL_OP_SAR, 64, INT, L, VEC, 1, "VESRAVG", V128, PLAIN},
    {ANVIL_OP_ROTL, 8, INT, L, VEC, 1, "VERLLVB", V128, PLAIN},
    {ANVIL_OP_ROTL, 16, INT, L, VEC, 1, "VERLLVH", V128, PLAIN},
    {ANVIL_OP_ROTL, 32, INT, L, VEC, 1, "VERLLVF", V128, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, L, VEC, 1, "VERLLVG", V128, PLAIN},
    {ANVIL_OP_SHL, 8, INT, U, VEC, 1, "VESLB", V128, PLAIN},
    {ANVIL_OP_SHL, 16, INT, U, VEC, 1, "VESLH", V128, PLAIN},
    {ANVIL_OP_SHL, 32, INT, U, VEC, 1, "VESLF", V128, PLAIN},
    {ANVIL_OP_SHR, 8, INT, U, VEC, 1, "VESRLB", V128, PLAIN},
    {ANVIL_OP_SHR, 16, INT, U, VEC, 1, "VESRLH", V128, PLAIN},
    {ANVIL_OP_SHR, 32, INT, U, VEC, 1, "VESRLF", V128, PLAIN},
    {ANVIL_OP_SAR, 8, INT, U, VEC, 1, "VESRAB", V128, PLAIN},
    {ANVIL_OP_SAR, 16, INT, U, VEC, 1, "VESRAH", V128, PLAIN},
    {ANVIL_OP_SAR, 32, INT, U, VEC, 1, "VESRAF", V128, PLAIN},
    {ANVIL_OP_ROTL, 8, INT, U, VEC, 1, "VERLLB", V128, PLAIN},
    {ANVIL_OP_ROTL, 16, INT, U, VEC, 1, "VERLLH", V128, PLAIN},
    {ANVIL_OP_ROTL, 32, INT, U, VEC, 1, "VERLLF", V128, PLAIN},

    /* Lane compares leave all ones or zeros: equality and greater than
     * (VCH signed, VCHL logical), swapped and complemented by VNO for the
     * others (anvil_vector_compare_from_eq_gt). */
    {ANVIL_OP_CMP_EQ, 8, INT, L, VEC, 1, "VCEQB", V128, PLAIN},
    {ANVIL_OP_CMP_EQ, 16, INT, L, VEC, 1, "VCEQH", V128, PLAIN},
    {ANVIL_OP_CMP_EQ, 32, INT, L, VEC, 1, "VCEQF", V128, PLAIN},
    {ANVIL_OP_CMP_EQ, 64, INT, L, VEC, 1, "VCEQG", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 8, INT, L, VEC, 2, "VCEQB", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 16, INT, L, VEC, 2, "VCEQH", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 32, INT, L, VEC, 2, "VCEQF", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 64, INT, L, VEC, 2, "VCEQG", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 8, INT, L, VEC, 1, "VCHB", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 16, INT, L, VEC, 1, "VCHH", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 32, INT, L, VEC, 1, "VCHF", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 64, INT, L, VEC, 1, "VCHG", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 8, INT, L, VEC, 1, "VCHB", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 16, INT, L, VEC, 1, "VCHH", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 32, INT, L, VEC, 1, "VCHF", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 64, INT, L, VEC, 1, "VCHG", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 8, INT, L, VEC, 2, "VCHB", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 16, INT, L, VEC, 2, "VCHH", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 32, INT, L, VEC, 2, "VCHF", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 64, INT, L, VEC, 2, "VCHG", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 8, INT, L, VEC, 2, "VCHB", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 16, INT, L, VEC, 2, "VCHH", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 32, INT, L, VEC, 2, "VCHF", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 64, INT, L, VEC, 2, "VCHG", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 8, INT, L, VEC, 1, "VCHLB", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 16, INT, L, VEC, 1, "VCHLH", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 32, INT, L, VEC, 1, "VCHLF", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 64, INT, L, VEC, 1, "VCHLG", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 8, INT, L, VEC, 1, "VCHLB", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 16, INT, L, VEC, 1, "VCHLH", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 32, INT, L, VEC, 1, "VCHLF", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 64, INT, L, VEC, 1, "VCHLG", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 8, INT, L, VEC, 2, "VCHLB", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 16, INT, L, VEC, 2, "VCHLH", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 32, INT, L, VEC, 2, "VCHLF", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 64, INT, L, VEC, 2, "VCHLG", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 8, INT, L, VEC, 2, "VCHLB", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 16, INT, L, VEC, 2, "VCHLH", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 32, INT, L, VEC, 2, "VCHLF", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 64, INT, L, VEC, 2, "VCHLG", V128, PLAIN},
    /* VFCEDB, VFCHEDB and VFCHDB, planned by anvil_mir_vector_fcmp. */
    {ANVIL_OP_FCMP, 64, FP, L, VEC, 2, "VFC*DB", V128, PLAIN},
    {ANVIL_OP_SELECT, 0, ANY, L, VEC, 1, "VSEL", V128, PLAIN},

    {ANVIL_OP_FADD, 64, FP, L, VEC, 1, "VFADB", V128, PLAIN},
    {ANVIL_OP_FSUB, 64, FP, L, VEC, 1, "VFSDB", V128, PLAIN},
    {ANVIL_OP_FMUL, 64, FP, L, VEC, 1, "VFMDB", V128, PLAIN},
    {ANVIL_OP_FDIV, 64, FP, L, VEC, 4, "VFDDB", V128, PLAIN},
    {ANVIL_OP_FMA, 64, FP, L, VEC, 1, "VFMADB", V128, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, L, VEC, 4, "VFSQDB", V128, PLAIN},
    {ANVIL_OP_FNEG, 64, FP, L, VEC, 1, "VFLCDB", V128, PLAIN},
    {ANVIL_OP_FABS, 64, FP, L, VEC, 1, "VFLPDB", V128, PLAIN},
    /* Single precision needs the vector-enhancements facility 1 (z14). */
    {ANVIL_OP_FCMP, 32, FP, L, VEC | ENH1, 2, "VFC*SB", V128, PLAIN},
    {ANVIL_OP_FADD, 32, FP, L, VEC | ENH1, 1, "VFASB", V128, PLAIN},
    {ANVIL_OP_FSUB, 32, FP, L, VEC | ENH1, 1, "VFSSB", V128, PLAIN},
    {ANVIL_OP_FMUL, 32, FP, L, VEC | ENH1, 1, "VFMSB", V128, PLAIN},
    {ANVIL_OP_FDIV, 32, FP, L, VEC | ENH1, 4, "VFDSB", V128, PLAIN},
    {ANVIL_OP_FMA, 32, FP, L, VEC | ENH1, 1, "VFMASB", V128, PLAIN},
    {ANVIL_OP_FSQRT, 32, FP, L, VEC | ENH1, 4, "VFSQSB", V128, PLAIN},
    {ANVIL_OP_FNEG, 32, FP, L, VEC | ENH1, 1, "VFLCSB", V128, PLAIN},
    {ANVIL_OP_FABS, 32, FP, L, VEC | ENH1, 1, "VFLPSB", V128, PLAIN},

    /* Reductions: the vector rotated by 8 bytes (VSLDB of it with itself)
     * and combined with it by the row's lane operation, then rotated by 4,
     * 2 and 1 bytes and combined, down to the lane width, so every lane
     * holds the result (anvil_vector_fold_steps, asm/vector.c).  An FPR
     * result is element 0, a general register takes it by VLGV (doublewords
     * in the 64-bit tail).  The cost counts two instructions for each of the
     * planner's folds (four for bytes, one for doublewords) and the move out
     * (none for an FPR result; the 31-bit target's copy from R0 adds one in
     * anvil_systemz_vector_operation_cost). */
    {ANVIL_OP_REDUCE_ADD, 8, INT, L, VEC, 9, "VAB", V128, PLAIN},
    {ANVIL_OP_REDUCE_ADD, 16, INT, L, VEC, 7, "VAH", V128, PLAIN},
    {ANVIL_OP_REDUCE_ADD, 32, INT, L, VEC, 5, "VAF", V128, PLAIN},
    {ANVIL_OP_REDUCE_OR, 8, INT, L, VEC, 9, "VO", V128, PLAIN},
    {ANVIL_OP_REDUCE_OR, 16, INT, L, VEC, 7, "VO", V128, PLAIN},
    {ANVIL_OP_REDUCE_OR, 32, INT, L, VEC, 5, "VO", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 8, INT, L, VEC, 9, "VN", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 16, INT, L, VEC, 7, "VN", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 32, INT, L, VEC, 5, "VN", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 8, INT, L, VEC, 9, "VX", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 16, INT, L, VEC, 7, "VX", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 32, INT, L, VEC, 5, "VX", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 8, INT, L, VEC, 9, "VMNB", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 16, INT, L, VEC, 7, "VMNH", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 32, INT, L, VEC, 5, "VMNF", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 8, INT, L, VEC, 9, "VMXB", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 16, INT, L, VEC, 7, "VMXH", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 32, INT, L, VEC, 5, "VMXF", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 8, INT, L, VEC, 9, "VMNLB", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 16, INT, L, VEC, 7, "VMNLH", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 32, INT, L, VEC, 5, "VMNLF", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 8, INT, L, VEC, 9, "VMXLB", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 16, INT, L, VEC, 7, "VMXLH", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 32, INT, L, VEC, 5, "VMXLF", V128, PLAIN},
    {ANVIL_OP_REDUCE_FADD, 64, FP, L, VEC, 2, "VFADB", V128, PLAIN},
    {ANVIL_OP_REDUCE_FADD, 32, FP, L, VEC | ENH1, 4, "VFASB", V128, PLAIN},

    /* Accumulations of narrow lanes (asm/vector.c prints them): zero-extended
     * into words or doublewords by the logical sums of their groups (VSUMB,
     * VSUMH, VSUMGH, VSUMGF; bytes into doublewords VSUMB then VSUMGF) and an
     * add; otherwise by the multiply-and-add of the even and of the odd lanes
     * by ones (VMAE and VMAO, logical VMALE and VMALO), in two rounds for a
     * sign extension by four.  The mnemonic names the first form. */
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W4, VEC, 3, "VSUMB", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W4, VEC, 3, "VSUMGH", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W8, VEC, 4, "VSUMB", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W2, VEC, 3, "VSUMH", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W2, VEC, 3, "VSUMGF", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 16, INT, W2, VEC, 3, "VMALEB", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 16, INT, W2, VEC, 3, "VMAEB", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W2, VEC, 3, "VMAEH", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W2, VEC, 3, "VMAEF", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W4, VEC, 6, "VMEB", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W4, VEC, 6, "VMEH", V128, PLAIN},

    /* Broadcasts: an FPR scalar is element 0 of its vector register (VREP
     * from it); a general register's low bits go in by VLVG, then VREP; a
     * constant a signed halfword holds by VREPI. */
    {ANVIL_OP_SPLAT, 32, FP, L, VEC, 1, "VREPF", V128, PLAIN},
    {ANVIL_OP_SPLAT, 64, FP, L, VEC, 1, "VREPG", V128, PLAIN},
    {ANVIL_OP_SPLAT, 8, INT, L, VEC, 2, "VREPB", V128, PLAIN},
    {ANVIL_OP_SPLAT, 16, INT, L, VEC, 2, "VREPH", V128, PLAIN},
    {ANVIL_OP_SPLAT, 32, INT, L, VEC, 2, "VREPF", V128, PLAIN},

    /* 64-bit general registers only (a 31-bit target holds a doubleword in
     * a word pair: z/Architecture mode): the doubleword broadcast (VLVGP of
     * the register twice), the doubleword lanes' common shift counts and
     * their reductions into a general register. */
    {ANVIL_OP_SPLAT, 64, INT, L, VEC | Z64, 1, "VLVGP", V128, PLAIN},
    {ANVIL_OP_SHL, 64, INT, U, VEC | Z64, 1, "VESLG", V128, PLAIN},
    {ANVIL_OP_SHR, 64, INT, U, VEC | Z64, 1, "VESRLG", V128, PLAIN},
    {ANVIL_OP_SAR, 64, INT, U, VEC | Z64, 1, "VESRAG", V128, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, U, VEC | Z64, 1, "VERLLG", V128, PLAIN},
    {ANVIL_OP_REDUCE_ADD, 64, INT, L, VEC | Z64, 3, "VAG", V128, PLAIN},
    {ANVIL_OP_REDUCE_OR, 64, INT, L, VEC | Z64, 3, "VO", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 64, INT, L, VEC | Z64, 3, "VN", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 64, INT, L, VEC | Z64, 3, "VX", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 64, INT, L, VEC | Z64, 3, "VMNG", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 64, INT, L, VEC | Z64, 3, "VMXG", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 64, INT, L, VEC | Z64, 3, "VMNLG", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 64, INT, L, VEC | Z64, 3, "VMXLG", V128, PLAIN},
};

const anvil_vector_isa_t *systemz_isa_table(size_t *count)
{
    *count = sizeof(systemz_isa) / sizeof(systemz_isa[0]);
    return systemz_isa;
}
