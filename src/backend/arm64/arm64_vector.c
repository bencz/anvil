/* AArch64 Advanced SIMD (NEON) 128-bit instructions as data: the cost hook,
 * MIR legality and the printer all read this table.  Mnemonics take the
 * arrangement of the lane width (.16b .8h .4s .2d) from the printer. */
#include "arm64_internal.h"

#define NEON ANVIL_FEATURE_ARM64_NEON
#define CSSC ANVIL_FEATURE_ARM64_CSSC
#define DOTPROD ANVIL_FEATURE_ARM64_DOTPROD
#define I8MM ANVIL_FEATURE_ARM64_I8MM
#define SVE (ANVIL_FEATURE_ARM64_NEON | ANVIL_FEATURE_ARM64_SVE)
#define L ANVIL_VECTOR_SHAPE_LANES
#define U ANVIL_VECTOR_SHAPE_UNIFORM
#define INT ANVIL_VECTOR_LANES_INT
#define FP ANVIL_VECTOR_LANES_FP
#define ANY ANVIL_VECTOR_LANES_ANY
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define PLAIN ANVIL_VECTOR_FORM_PLAIN
#define W2 ANVIL_VECTOR_SHAPE_WIDEN2
#define W4 ANVIL_VECTOR_SHAPE_WIDEN4
#define W8 ANVIL_VECTOR_SHAPE_WIDEN8
#define WL ANVIL_VECTOR_SHAPE_WIDEN_LOW
#define WH ANVIL_VECTOR_SHAPE_WIDEN_HIGH
#define N ANVIL_VECTOR_SHAPE_NARROW
#define V128 ANVIL_MIR_WIDTH(128)
#define ACROSS ARM64_FORM_ACROSS
#define HALVES ARM64_FORM_HALVES

const anvil_vector_isa_t arm64_vector_isa[] = {
    {ANVIL_OP_LOAD, 0, ANY, L, NEON, 1, "ldr", V128, PLAIN},
    {ANVIL_OP_STORE, 0, ANY, L, NEON, 1, "str", V128, PLAIN},
    /* SVE: the first `count` lanes (UNIFORM: the count in a general
     * register), whilelo making them p0's, then a predicated contiguous
     * access of the register whose low 128 bits are the NEON vector.  A
     * lane past the count neither faults nor is written, and loads as zero. */
    {ANVIL_OP_MASKED_LOAD, 0, ANY, U, SVE, 2, "ld1", V128, PLAIN},
    {ANVIL_OP_MASKED_STORE, 0, ANY, U, SVE, 2, "st1", V128, PLAIN},

    {ANVIL_OP_FADD, 32, FP, L, NEON, 1, "fadd", V128, PLAIN},
    {ANVIL_OP_FADD, 64, FP, L, NEON, 1, "fadd", V128, PLAIN},
    {ANVIL_OP_FSUB, 32, FP, L, NEON, 1, "fsub", V128, PLAIN},
    {ANVIL_OP_FSUB, 64, FP, L, NEON, 1, "fsub", V128, PLAIN},
    {ANVIL_OP_FMUL, 32, FP, L, NEON, 1, "fmul", V128, PLAIN},
    {ANVIL_OP_FMUL, 64, FP, L, NEON, 1, "fmul", V128, PLAIN},
    {ANVIL_OP_FDIV, 32, FP, L, NEON, 4, "fdiv", V128, PLAIN},
    {ANVIL_OP_FDIV, 64, FP, L, NEON, 4, "fdiv", V128, PLAIN},
    /* fmla accumulates into its destination; fmadd takes four registers. */
    {ANVIL_OP_FMA, 32, FP, L, NEON, 1, "fmla", V128, PLAIN},
    {ANVIL_OP_FMA, 64, FP, L, NEON, 1, "fmla", V128, PLAIN},
    {ANVIL_OP_FMA, 32, FP, S, 0, 1, "fmadd", 0, PLAIN},
    {ANVIL_OP_FMA, 64, FP, S, 0, 1, "fmadd", 0, PLAIN},
    {ANVIL_OP_FSQRT, 32, FP, L, NEON, 4, "fsqrt", V128, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, L, NEON, 4, "fsqrt", V128, PLAIN},
    {ANVIL_OP_FSQRT, 32, FP, S, 0, 4, "fsqrt", 0, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, S, 0, 4, "fsqrt", 0, PLAIN},
    /* Rotate left as ror by the negated count. */
    {ANVIL_OP_ROTL, 32, INT, S, 0, 2, "ror", 0, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, S, 0, 2, "ror", 0, PLAIN},
    /* |x|: cmp x, #0 then cneg on mi. */
    {ANVIL_OP_ABS, 32, INT, S, 0, 2, "cneg", 0, PLAIN},
    {ANVIL_OP_ABS, 64, INT, S, 0, 2, "cneg", 0, PLAIN},
    /* High half of a product; 32-bit takes the 64-bit product's upper
     * word (umull/smull, then lsr #32). */
    {ANVIL_OP_UMULH, 32, INT, S, 0, 2, "umull", 0, PLAIN},
    {ANVIL_OP_UMULH, 64, INT, S, 0, 2, "umulh", 0, PLAIN},
    {ANVIL_OP_SMULH, 32, INT, S, 0, 2, "smull", 0, PLAIN},
    {ANVIL_OP_SMULH, 64, INT, S, 0, 2, "smulh", 0, PLAIN},
    /* Bit counts and byte swaps on general registers: clz counts zero's
     * width; trailing zeros as clz of the bit-reversed value (rbit, clz);
     * the population through a SIMD register (fmov, cnt, addv, fmov). */
    {ANVIL_OP_CTLZ, 32, INT, S, 0, 1, "clz", 0, PLAIN},
    {ANVIL_OP_CTLZ, 64, INT, S, 0, 1, "clz", 0, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, S, 0, 2, "rbit", 0, PLAIN},
    {ANVIL_OP_CTTZ, 64, INT, S, 0, 2, "rbit", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, NEON, 4, "cnt", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, NEON, 4, "cnt", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, 0, 1, "rev", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, S, 0, 1, "rev", 0, PLAIN},
    /* Integer minimum and maximum of two registers (CSSC). */
    {ANVIL_OP_SMIN, 32, INT, S, CSSC, 1, "smin", 0, PLAIN},
    {ANVIL_OP_SMIN, 64, INT, S, CSSC, 1, "smin", 0, PLAIN},
    {ANVIL_OP_SMAX, 32, INT, S, CSSC, 1, "smax", 0, PLAIN},
    {ANVIL_OP_SMAX, 64, INT, S, CSSC, 1, "smax", 0, PLAIN},
    {ANVIL_OP_UMIN, 32, INT, S, CSSC, 1, "umin", 0, PLAIN},
    {ANVIL_OP_UMIN, 64, INT, S, CSSC, 1, "umin", 0, PLAIN},
    {ANVIL_OP_UMAX, 32, INT, S, CSSC, 1, "umax", 0, PLAIN},
    {ANVIL_OP_UMAX, 64, INT, S, CSSC, 1, "umax", 0, PLAIN},

    /* dup: lane 0 of an FP register, or a general register. */
    {ANVIL_OP_SPLAT, 32, FP, L, NEON, 1, "dup", V128, PLAIN},
    {ANVIL_OP_SPLAT, 64, FP, L, NEON, 1, "dup", V128, PLAIN},
    {ANVIL_OP_SPLAT, 0, INT, L, NEON, 1, "dup", V128, PLAIN},

    {ANVIL_OP_ADD, 0, INT, L, NEON, 1, "add", V128, PLAIN},
    {ANVIL_OP_SUB, 0, INT, L, NEON, 1, "sub", V128, PLAIN},
    /* Bit counts: cnt counts bytes, which uaddlp sums pairwise into each
     * wider lane; byte swaps within each lane (the printer arranges the
     * bytes). */
    {ANVIL_OP_CTPOP, 8, INT, L, NEON, 1, "cnt", V128, PLAIN},
    {ANVIL_OP_CTPOP, 16, INT, L, NEON, 2, "cnt", V128, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, L, NEON, 3, "cnt", V128, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, L, NEON, 4, "cnt", V128, PLAIN},
    {ANVIL_OP_CTLZ, 8, INT, L, NEON, 1, "clz", V128, PLAIN},
    {ANVIL_OP_CTLZ, 16, INT, L, NEON, 1, "clz", V128, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, L, NEON, 1, "clz", V128, PLAIN},
    {ANVIL_OP_BSWAP, 16, INT, L, NEON, 1, "rev16", V128, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, L, NEON, 1, "rev32", V128, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, L, NEON, 1, "rev64", V128, PLAIN},
    {ANVIL_OP_ABS, 0, INT, L, NEON, 1, "abs", V128, PLAIN},
    {ANVIL_OP_MUL, 8, INT, L, NEON, 1, "mul", V128, PLAIN},
    {ANVIL_OP_MUL, 16, INT, L, NEON, 1, "mul", V128, PLAIN},
    {ANVIL_OP_MUL, 32, INT, L, NEON, 1, "mul", V128, PLAIN},
    /* Saturating arithmetic, every lane width. */
    {ANVIL_OP_ADD_SAT_U, 0, INT, L, NEON, 1, "uqadd", V128, PLAIN},
    {ANVIL_OP_ADD_SAT_S, 0, INT, L, NEON, 1, "sqadd", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_U, 0, INT, L, NEON, 1, "uqsub", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_S, 0, INT, L, NEON, 1, "sqsub", V128, PLAIN},
    {ANVIL_OP_AND, 0, INT, L, NEON, 1, "and", V128, PLAIN},
    {ANVIL_OP_OR, 0, INT, L, NEON, 1, "orr", V128, PLAIN},
    {ANVIL_OP_XOR, 0, INT, L, NEON, 1, "eor", V128, PLAIN},

    /* Register shifts go left by a signed per-lane count; the printer
     * negates the count for right shifts (and dups a uniform one). */
    {ANVIL_OP_SHL, 0, INT, L, NEON, 1, "ushl", V128, PLAIN},
    {ANVIL_OP_SHR, 0, INT, L, NEON, 2, "ushl", V128, PLAIN},
    {ANVIL_OP_SAR, 0, INT, L, NEON, 2, "sshl", V128, PLAIN},
    {ANVIL_OP_SHL, 0, INT, U, NEON, 2, "ushl", V128, PLAIN},
    {ANVIL_OP_SHR, 0, INT, U, NEON, 2, "ushl", V128, PLAIN},
    {ANVIL_OP_SAR, 0, INT, U, NEON, 2, "sshl", V128, PLAIN},

    /* Lane compares produce all-ones / zero masks; the printer swaps
     * operands for < and <=, and complements (mvn) for != and the
     * unordered FP predicates. */
    {ANVIL_OP_CMP_EQ, 0, INT, L, NEON, 1, "cmeq", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 0, INT, L, NEON, 2, "cmeq", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 0, INT, L, NEON, 1, "cmgt", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 0, INT, L, NEON, 1, "cmgt", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 0, INT, L, NEON, 1, "cmge", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 0, INT, L, NEON, 1, "cmge", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 0, INT, L, NEON, 1, "cmhi", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 0, INT, L, NEON, 1, "cmhi", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 0, INT, L, NEON, 1, "cmhs", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 0, INT, L, NEON, 1, "cmhs", V128, PLAIN},
    {ANVIL_OP_FCMP, 32, FP, L, NEON, 2, "fcm", V128, PLAIN},
    {ANVIL_OP_FCMP, 64, FP, L, NEON, 2, "fcm", V128, PLAIN},

    /* bsl/bit/bif, whichever keeps the inputs the destination aliases. */
    {ANVIL_OP_SELECT, 0, ANY, L, NEON, 1, "bsl", V128, PLAIN},

    /* Reductions: across-lane instructions (ACROSS: addv, smaxv...),
     * pairwise faddp for FP, and for the bitwise ones and mul (no
     * across-lane form) halves folded with ext and the operation named
     * (HALVES).  REDUCE_OR's cost is that of a lane mask (umaxv), the form
     * every vectorized exit test uses. */
    {ANVIL_OP_REDUCE_OR, 0, INT, L, NEON, 2, "orr", V128, HALVES},
    {ANVIL_OP_REDUCE_ADD, 8, INT, L, NEON, 2, "addv", V128, ACROSS},
    {ANVIL_OP_REDUCE_ADD, 16, INT, L, NEON, 2, "addv", V128, ACROSS},
    {ANVIL_OP_REDUCE_ADD, 32, INT, L, NEON, 2, "addv", V128, ACROSS},
    {ANVIL_OP_REDUCE_ADD, 64, INT, L, NEON, 2, "addp", V128, ACROSS},
    {ANVIL_OP_REDUCE_SMAX, 8, INT, L, NEON, 2, "smaxv", V128, ACROSS},
    {ANVIL_OP_REDUCE_SMAX, 16, INT, L, NEON, 2, "smaxv", V128, ACROSS},
    {ANVIL_OP_REDUCE_SMAX, 32, INT, L, NEON, 2, "smaxv", V128, ACROSS},
    {ANVIL_OP_REDUCE_SMIN, 8, INT, L, NEON, 2, "sminv", V128, ACROSS},
    {ANVIL_OP_REDUCE_SMIN, 16, INT, L, NEON, 2, "sminv", V128, ACROSS},
    {ANVIL_OP_REDUCE_SMIN, 32, INT, L, NEON, 2, "sminv", V128, ACROSS},
    {ANVIL_OP_REDUCE_UMAX, 8, INT, L, NEON, 2, "umaxv", V128, ACROSS},
    {ANVIL_OP_REDUCE_UMAX, 16, INT, L, NEON, 2, "umaxv", V128, ACROSS},
    {ANVIL_OP_REDUCE_UMAX, 32, INT, L, NEON, 2, "umaxv", V128, ACROSS},
    {ANVIL_OP_REDUCE_UMIN, 8, INT, L, NEON, 2, "uminv", V128, ACROSS},
    {ANVIL_OP_REDUCE_UMIN, 16, INT, L, NEON, 2, "uminv", V128, ACROSS},
    {ANVIL_OP_REDUCE_UMIN, 32, INT, L, NEON, 2, "uminv", V128, ACROSS},
    {ANVIL_OP_REDUCE_AND, 8, INT, L, NEON, 6, "and", V128, HALVES},
    {ANVIL_OP_REDUCE_AND, 16, INT, L, NEON, 5, "and", V128, HALVES},
    {ANVIL_OP_REDUCE_AND, 32, INT, L, NEON, 4, "and", V128, HALVES},
    {ANVIL_OP_REDUCE_AND, 64, INT, L, NEON, 3, "and", V128, HALVES},
    {ANVIL_OP_REDUCE_XOR, 8, INT, L, NEON, 6, "eor", V128, HALVES},
    {ANVIL_OP_REDUCE_XOR, 16, INT, L, NEON, 5, "eor", V128, HALVES},
    {ANVIL_OP_REDUCE_XOR, 32, INT, L, NEON, 4, "eor", V128, HALVES},
    {ANVIL_OP_REDUCE_XOR, 64, INT, L, NEON, 3, "eor", V128, HALVES},
    {ANVIL_OP_REDUCE_MUL, 8, INT, L, NEON, 10, "mul", V128, HALVES},
    {ANVIL_OP_REDUCE_MUL, 16, INT, L, NEON, 8, "mul", V128, HALVES},
    {ANVIL_OP_REDUCE_MUL, 32, INT, L, NEON, 6, "mul", V128, HALVES},
    {ANVIL_OP_REDUCE_FADD, 32, FP, L, NEON, 2, "faddp", V128, PLAIN},
    {ANVIL_OP_REDUCE_FADD, 64, FP, L, NEON, 1, "faddp", V128, PLAIN},

    /* Narrow lanes summed into wider accumulator lanes (lane width is the
     * accumulator's): pairwise widening adds (uaddlp/saddlp) into the
     * temporary until one doubling remains, which uadalp/sadalp
     * accumulates. */
    {ANVIL_OP_ACCUM_ZEXT, 16, INT, W2, NEON, 1, "uadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W2, NEON, 1, "uadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W2, NEON, 1, "uadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W4, NEON, 2, "uadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W4, NEON, 2, "uadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W8, NEON, 3, "uadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 16, INT, W2, NEON, 1, "sadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W2, NEON, 1, "sadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W2, NEON, 1, "sadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W4, NEON, 2, "sadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W4, NEON, 2, "sadalp", V128, PLAIN},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W8, NEON, 3, "sadalp", V128, PLAIN},

    /* Products of narrow lanes summed into wider lanes (DOT_*; the lane
     * width is the accumulator's): four byte products into each word by
     * sdot/udot (DOTPROD) and usdot (I8MM), which the printer tells by
     * their features; without them byte products as halfwords
     * (smull/umull and the high-half form) accumulated pairwise
     * (sadalp/uadalp), and products of lanes half as wide accumulated by
     * the long multiply-add (smlal/umlal and the high-half form). */
    {ANVIL_OP_DOT_SEXT, 32, INT, W4, DOTPROD, 1, "sdot", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 32, INT, W4, DOTPROD, 1, "udot", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT_SEXT, 32, INT, W4, I8MM, 1, "usdot", V128, PLAIN},
    {ANVIL_OP_DOT_SEXT, 32, INT, W4, NEON, 4, "smull", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 32, INT, W4, NEON, 4, "umull", V128, PLAIN},
    {ANVIL_OP_DOT_SEXT, 64, INT, W4, NEON, 4, "smull", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 64, INT, W4, NEON, 4, "umull", V128, PLAIN},
    {ANVIL_OP_DOT_SEXT, 32, INT, W2, NEON, 2, "smlal", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 32, INT, W2, NEON, 2, "umlal", V128, PLAIN},
    {ANVIL_OP_DOT_SEXT, 64, INT, W2, NEON, 2, "smlal", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 64, INT, W2, NEON, 2, "umlal", V128, PLAIN},

    {ANVIL_OP_FNEG, 32, FP, L, NEON, 1, "fneg", V128, PLAIN},
    {ANVIL_OP_FNEG, 64, FP, L, NEON, 1, "fneg", V128, PLAIN},
    {ANVIL_OP_FABS, 32, FP, L, NEON, 1, "fabs", V128, PLAIN},
    {ANVIL_OP_FABS, 64, FP, L, NEON, 1, "fabs", V128, PLAIN},
    /* Integer minimum and maximum (no doubleword form). */
    {ANVIL_OP_SMIN, 8, INT, L, NEON, 1, "smin", V128, PLAIN},
    {ANVIL_OP_SMIN, 16, INT, L, NEON, 1, "smin", V128, PLAIN},
    {ANVIL_OP_SMIN, 32, INT, L, NEON, 1, "smin", V128, PLAIN},
    {ANVIL_OP_SMAX, 8, INT, L, NEON, 1, "smax", V128, PLAIN},
    {ANVIL_OP_SMAX, 16, INT, L, NEON, 1, "smax", V128, PLAIN},
    {ANVIL_OP_SMAX, 32, INT, L, NEON, 1, "smax", V128, PLAIN},
    {ANVIL_OP_UMIN, 8, INT, L, NEON, 1, "umin", V128, PLAIN},
    {ANVIL_OP_UMIN, 16, INT, L, NEON, 1, "umin", V128, PLAIN},
    {ANVIL_OP_UMIN, 32, INT, L, NEON, 1, "umin", V128, PLAIN},
    {ANVIL_OP_UMAX, 8, INT, L, NEON, 1, "umax", V128, PLAIN},
    {ANVIL_OP_UMAX, 16, INT, L, NEON, 1, "umax", V128, PLAIN},
    {ANVIL_OP_UMAX, 32, INT, L, NEON, 1, "umax", V128, PLAIN},

    /* Lane conversions (the lane width is the result's).  Same-width ones
     * convert in place, rounding toward zero into integers. */
    {ANVIL_OP_SITOFP, 32, FP, L, NEON, 1, "scvtf", V128, PLAIN},
    {ANVIL_OP_SITOFP, 64, FP, L, NEON, 1, "scvtf", V128, PLAIN},
    {ANVIL_OP_UITOFP, 32, FP, L, NEON, 1, "ucvtf", V128, PLAIN},
    {ANVIL_OP_UITOFP, 64, FP, L, NEON, 1, "ucvtf", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 32, INT, L, NEON, 1, "fcvtzs", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 64, INT, L, NEON, 1, "fcvtzs", V128, PLAIN},
    {ANVIL_OP_FPTOUI, 32, INT, L, NEON, 1, "fcvtzu", V128, PLAIN},
    {ANVIL_OP_FPTOUI, 64, INT, L, NEON, 1, "fcvtzu", V128, PLAIN},
    /* Widening: the low half (the "2" form: the high one) extended
     * (sxtl, uxtl) or lengthened (fcvtl); a conversion across kinds
     * converts the widened lanes in place after it. */
    {ANVIL_OP_SEXT, 16, INT, WL, NEON, 1, "sxtl", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WL, NEON, 1, "sxtl", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WL, NEON, 1, "sxtl", V128, PLAIN},
    {ANVIL_OP_SEXT, 16, INT, WH, NEON, 1, "sxtl", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WH, NEON, 1, "sxtl", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WH, NEON, 1, "sxtl", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WL, NEON, 1, "uxtl", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WL, NEON, 1, "uxtl", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WL, NEON, 1, "uxtl", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WH, NEON, 1, "uxtl", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WH, NEON, 1, "uxtl", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WH, NEON, 1, "uxtl", V128, PLAIN},
    {ANVIL_OP_FPEXT, 64, FP, WL, NEON, 1, "fcvtl", V128, PLAIN},
    {ANVIL_OP_FPEXT, 64, FP, WH, NEON, 1, "fcvtl", V128, PLAIN},
    {ANVIL_OP_SITOFP, 64, FP, WL, NEON, 2, "sxtl", V128, PLAIN},
    {ANVIL_OP_SITOFP, 64, FP, WH, NEON, 2, "sxtl", V128, PLAIN},
    {ANVIL_OP_UITOFP, 64, FP, WL, NEON, 2, "uxtl", V128, PLAIN},
    {ANVIL_OP_UITOFP, 64, FP, WH, NEON, 2, "uxtl", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 64, INT, WL, NEON, 2, "fcvtl", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 64, INT, WH, NEON, 2, "fcvtl", V128, PLAIN},
    {ANVIL_OP_FPTOUI, 64, INT, WL, NEON, 2, "fcvtl", V128, PLAIN},
    {ANVIL_OP_FPTOUI, 64, INT, WH, NEON, 2, "fcvtl", V128, PLAIN},
    /* Narrowing: uzp1 keeps the low half of every lane of both inputs;
     * fcvtn/fcvtn2 shorten doubles; doubles to words convert in place to
     * doublewords first.  An integer to a narrower FP lane would round
     * twice, so it has no row. */
    {ANVIL_OP_TRUNC, 8, INT, N, NEON, 1, "uzp1", V128, PLAIN},
    {ANVIL_OP_TRUNC, 16, INT, N, NEON, 1, "uzp1", V128, PLAIN},
    {ANVIL_OP_TRUNC, 32, INT, N, NEON, 1, "uzp1", V128, PLAIN},
    {ANVIL_OP_FPTRUNC, 32, FP, N, NEON, 2, "fcvtn", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 32, INT, N, NEON, 3, "fcvtzs", V128, PLAIN},
    {ANVIL_OP_FPTOUI, 32, INT, N, NEON, 3, "fcvtzu", V128, PLAIN},
};

const size_t arm64_vector_isa_count = sizeof(arm64_vector_isa) / sizeof(arm64_vector_isa[0]);

unsigned arm64_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    return anvil_vector_isa_cost(arm64_vector_isa, arm64_vector_isa_count, be->ctx, operation, type, shape);
}

size_t arm64_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element)
{
    return anvil_vector_isa_widest_bytes(arm64_vector_isa, arm64_vector_isa_count, be->ctx, element);
}
