/* PowerPC 128-bit vector instructions as data: the cost hook, MIR legality
 * and the printer all read this table.  Vectors live in the AltiVec
 * registers (VSX 32-63): VSX instructions (PPC_FORM_VSX or PPC_FORM_FMA_VSX)
 * name them vs32-vs63, AltiVec ones v0-v31.  lxvd2x/stxvd2x keep every
 * aligned lane whole on both endiannesses, so lane-wise operations are
 * exact. */
#include "ppc_internal.h"

#define VMX ANVIL_FEATURE_PPC_ALTIVEC
#define VSX ANVIL_FEATURE_PPC_VSX
#define FSQRT ANVIL_FEATURE_PPC_FSQRT
#define P8 (ANVIL_FEATURE_PPC_VSX | ANVIL_FEATURE_PPC_POWER8_VEC)
#define P8_MOVE PPC_FEATURES_VECTOR_MOVES
#define P9 (ANVIL_FEATURE_PPC_VSX | ANVIL_FEATURE_PPC_POWER9_VEC)
#define POPCNTB ANVIL_FEATURE_PPC_POPCNTB
#define POPCNTD ANVIL_FEATURE_PPC_POPCNTD
#define ISA300 ANVIL_FEATURE_PPC_ISA300
#define ISA310 ANVIL_FEATURE_PPC_ISA310
#define LDBRX ANVIL_FEATURE_PPC_LDBRX
#define L ANVIL_VECTOR_SHAPE_LANES
#define U ANVIL_VECTOR_SHAPE_UNIFORM
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE
#define INT ANVIL_VECTOR_LANES_INT
#define FP ANVIL_VECTOR_LANES_FP
#define ANY ANVIL_VECTOR_LANES_ANY
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define PLAIN ANVIL_VECTOR_FORM_PLAIN
#define VSR PPC_FORM_VSX
#define GROUPS PPC_FORM_SUM_GROUPS
#define PRODUCTS PPC_FORM_SUM_PRODUCTS
#define WORDS PPC_FORM_WORDS
#define G64 ANVIL_FEATURE_PPC_64BIT_MODE
#define W2 ANVIL_VECTOR_SHAPE_WIDEN2
#define W4 ANVIL_VECTOR_SHAPE_WIDEN4
#define WL ANVIL_VECTOR_SHAPE_WIDEN_LOW
#define WH ANVIL_VECTOR_SHAPE_WIDEN_HIGH
#define N ANVIL_VECTOR_SHAPE_NARROW
#define V128 ANVIL_MIR_WIDTH(128)
#define W8 ANVIL_VECTOR_SHAPE_WIDEN8

const anvil_vector_isa_t ppc_vector_isa[] = {
    {ANVIL_OP_LOAD, 0, ANY, L, VSX, 1, "lxvd2x", V128, PLAIN},
    {ANVIL_OP_STORE, 0, ANY, L, VSX, 1, "stxvd2x", V128, PLAIN},

    {ANVIL_OP_FADD, 32, FP, L, VSX, 1, "xvaddsp", V128, VSR},
    {ANVIL_OP_FADD, 64, FP, L, VSX, 1, "xvadddp", V128, VSR},
    {ANVIL_OP_FSUB, 32, FP, L, VSX, 1, "xvsubsp", V128, VSR},
    {ANVIL_OP_FSUB, 64, FP, L, VSX, 1, "xvsubdp", V128, VSR},
    {ANVIL_OP_FMUL, 32, FP, L, VSX, 1, "xvmulsp", V128, VSR},
    {ANVIL_OP_FMUL, 64, FP, L, VSX, 1, "xvmuldp", V128, VSR},
    {ANVIL_OP_FDIV, 32, FP, L, VSX, 4, "xvdivsp", V128, VSR},
    {ANVIL_OP_FDIV, 64, FP, L, VSX, 4, "xvdivdp", V128, VSR},
    /* xvmadda accumulates into its target (xvmaddm, multiplying it, when the
     * target holds a multiplicand); fmadd(s) takes four registers. */
    {ANVIL_OP_FMA, 32, FP, L, VSX, 1, "xvmaddasp", V128, PPC_FORM_FMA_VSX},
    {ANVIL_OP_FMA, 64, FP, L, VSX, 1, "xvmaddadp", V128, PPC_FORM_FMA_VSX},
    {ANVIL_OP_FMA, 32, FP, S, 0, 1, "fmadds", 0, PLAIN},
    {ANVIL_OP_FMA, 64, FP, S, 0, 1, "fmadd", 0, PLAIN},
    /* fsqrt(s) is an optional instruction (absent on the G3 and G4). */
    {ANVIL_OP_FSQRT, 32, FP, L, VSX, 4, "xvsqrtsp", V128, VSR},
    {ANVIL_OP_FSQRT, 64, FP, L, VSX, 4, "xvsqrtdp", V128, VSR},
    {ANVIL_OP_FSQRT, 32, FP, S, FSQRT, 4, "fsqrts", 0, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, S, FSQRT, 4, "fsqrt", 0, PLAIN},
    {ANVIL_OP_ROTL, 32, INT, S, 0, 1, "rotlw", 0, PLAIN},
    /* |x|: (x ^ s) - s, s the sign spread (srawi/sradi into r0). */
    {ANVIL_OP_ABS, 32, INT, S, 0, 3, "srawi", 0, PLAIN},
    /* High half of a word product (the doubleword forms are 64-bit mode
     * only, below). */
    {ANVIL_OP_UMULH, 32, INT, S, 0, 2, "mulhwu", 0, PLAIN},
    {ANVIL_OP_SMULH, 32, INT, S, 0, 2, "mulhw", 0, PLAIN},
    /* Bit counts (zero's is the width): popcntb leaves each byte's count,
     * which the printer sums (ppc_emit_bit_operation); without brw, a
     * rotate and two inserts swap a word's bytes.  The byte-reversed
     * accesses are X-forms. */
    {ANVIL_OP_CTLZ, 32, INT, S, 0, 1, "cntlzw", 0, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, S, ISA300, 1, "cnttzw", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, POPCNTD, 1, "popcntw", 0, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, S, POPCNTB, 4, "popcntb", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, ISA310, 1, "brw", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, 0, 3, "rlwimi", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, LD, 0, 1, "lwbrx", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, ST, 0, 1, "stwbrx", 0, PLAIN},

    /* Broadcasts: an FPR scalar is doubleword 0 of its VSR in double
     * format; a GPR moves in directly (POWER8) and splats from v0. */
    {ANVIL_OP_SPLAT, 32, FP, L, VSX, 2, "xxspltw", V128, VSR},
    {ANVIL_OP_SPLAT, 64, FP, L, VSX, 1, "xxpermdi", V128, VSR},
    {ANVIL_OP_SPLAT, 8, INT, L, P8_MOVE, 2, "vspltb", V128, PLAIN},
    {ANVIL_OP_SPLAT, 16, INT, L, P8_MOVE, 2, "vsplth", V128, PLAIN},
    {ANVIL_OP_SPLAT, 32, INT, L, P8_MOVE, 2, "xxspltw", V128, VSR},

    {ANVIL_OP_ADD, 8, INT, L, VSX, 1, "vaddubm", V128, PLAIN},
    {ANVIL_OP_ADD, 16, INT, L, VSX, 1, "vadduhm", V128, PLAIN},
    {ANVIL_OP_ADD, 32, INT, L, VSX, 1, "vadduwm", V128, PLAIN},
    {ANVIL_OP_ADD, 64, INT, L, P8, 1, "vaddudm", V128, PLAIN},
    {ANVIL_OP_SUB, 8, INT, L, VSX, 1, "vsububm", V128, PLAIN},
    {ANVIL_OP_SUB, 16, INT, L, VSX, 1, "vsubuhm", V128, PLAIN},
    {ANVIL_OP_SUB, 32, INT, L, VSX, 1, "vsubuwm", V128, PLAIN},
    {ANVIL_OP_SUB, 64, INT, L, P8, 1, "vsubudm", V128, PLAIN},
    /* No integer absolute value: max(x, 0 - x), the subtraction's row. */
    {ANVIL_OP_ABS, 8, INT, L, VSX, 3, "vmaxsb", V128, PLAIN},
    {ANVIL_OP_ABS, 16, INT, L, VSX, 3, "vmaxsh", V128, PLAIN},
    {ANVIL_OP_ABS, 32, INT, L, VSX, 3, "vmaxsw", V128, PLAIN},
    {ANVIL_OP_ABS, 64, INT, L, P8, 3, "vmaxsd", V128, PLAIN},
    /* Halfword products add a zero vector the printer builds in v0. */
    {ANVIL_OP_MUL, 16, INT, L, VSX, 2, "vmladduhm", V128, PLAIN},
    {ANVIL_OP_MUL, 32, INT, L, P8, 2, "vmuluwm", V128, PLAIN},
    /* Saturating arithmetic on bytes, halfwords and words. */
    {ANVIL_OP_ADD_SAT_U, 8, INT, L, VSX, 1, "vaddubs", V128, PLAIN},
    {ANVIL_OP_ADD_SAT_U, 16, INT, L, VSX, 1, "vadduhs", V128, PLAIN},
    {ANVIL_OP_ADD_SAT_U, 32, INT, L, VSX, 1, "vadduws", V128, PLAIN},
    {ANVIL_OP_ADD_SAT_S, 8, INT, L, VSX, 1, "vaddsbs", V128, PLAIN},
    {ANVIL_OP_ADD_SAT_S, 16, INT, L, VSX, 1, "vaddshs", V128, PLAIN},
    {ANVIL_OP_ADD_SAT_S, 32, INT, L, VSX, 1, "vaddsws", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_U, 8, INT, L, VSX, 1, "vsububs", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_U, 16, INT, L, VSX, 1, "vsubuhs", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_U, 32, INT, L, VSX, 1, "vsubuws", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_S, 8, INT, L, VSX, 1, "vsubsbs", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_S, 16, INT, L, VSX, 1, "vsubshs", V128, PLAIN},
    {ANVIL_OP_SUB_SAT_S, 32, INT, L, VSX, 1, "vsubsws", V128, PLAIN},
    /* Bit counts per lane (zero's is the lane width), byte swaps within
     * each lane. */
    {ANVIL_OP_CTPOP, 8, INT, L, P8, 1, "vpopcntb", V128, PLAIN},
    {ANVIL_OP_CTPOP, 16, INT, L, P8, 1, "vpopcnth", V128, PLAIN},
    {ANVIL_OP_CTPOP, 32, INT, L, P8, 1, "vpopcntw", V128, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, L, P8, 1, "vpopcntd", V128, PLAIN},
    {ANVIL_OP_CTLZ, 8, INT, L, P8, 1, "vclzb", V128, PLAIN},
    {ANVIL_OP_CTLZ, 16, INT, L, P8, 1, "vclzh", V128, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, L, P8, 1, "vclzw", V128, PLAIN},
    {ANVIL_OP_CTLZ, 64, INT, L, P8, 1, "vclzd", V128, PLAIN},
    {ANVIL_OP_CTTZ, 8, INT, L, P9, 1, "vctzb", V128, PLAIN},
    {ANVIL_OP_CTTZ, 16, INT, L, P9, 1, "vctzh", V128, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, L, P9, 1, "vctzw", V128, PLAIN},
    {ANVIL_OP_CTTZ, 64, INT, L, P9, 1, "vctzd", V128, PLAIN},
    {ANVIL_OP_BSWAP, 16, INT, L, P9, 1, "xxbrh", V128, VSR},
    {ANVIL_OP_BSWAP, 32, INT, L, P9, 1, "xxbrw", V128, VSR},
    {ANVIL_OP_BSWAP, 64, INT, L, P9, 1, "xxbrd", V128, VSR},
    {ANVIL_OP_AND, 0, INT, L, VSX, 1, "vand", V128, PLAIN},
    {ANVIL_OP_OR, 0, INT, L, VSX, 1, "vor", V128, PLAIN},
    {ANVIL_OP_XOR, 0, INT, L, VSX, 1, "vxor", V128, PLAIN},

    /* Per-lane counts (modulo the lane width). */
    {ANVIL_OP_SHL, 8, INT, L, VSX, 1, "vslb", V128, PLAIN},
    {ANVIL_OP_SHL, 16, INT, L, VSX, 1, "vslh", V128, PLAIN},
    {ANVIL_OP_SHL, 32, INT, L, VSX, 1, "vslw", V128, PLAIN},
    {ANVIL_OP_SHL, 64, INT, L, P8, 1, "vsld", V128, PLAIN},
    {ANVIL_OP_SHR, 8, INT, L, VSX, 1, "vsrb", V128, PLAIN},
    {ANVIL_OP_SHR, 16, INT, L, VSX, 1, "vsrh", V128, PLAIN},
    {ANVIL_OP_SHR, 32, INT, L, VSX, 1, "vsrw", V128, PLAIN},
    {ANVIL_OP_SHR, 64, INT, L, P8, 1, "vsrd", V128, PLAIN},
    {ANVIL_OP_SAR, 8, INT, L, VSX, 1, "vsrab", V128, PLAIN},
    {ANVIL_OP_SAR, 16, INT, L, VSX, 1, "vsrah", V128, PLAIN},
    {ANVIL_OP_SAR, 32, INT, L, VSX, 1, "vsraw", V128, PLAIN},
    {ANVIL_OP_SAR, 64, INT, L, P8, 1, "vsrad", V128, PLAIN},

    /* Lane compares produce all-ones / zero masks: the printer swaps
     * operands for < and complements (vnor/xxlnor) for !=, >=, <= and the
     * unordered FP predicates. */
    {ANVIL_OP_CMP_EQ, 8, INT, L, VSX, 1, "vcmpequb", V128, PLAIN},
    {ANVIL_OP_CMP_EQ, 16, INT, L, VSX, 1, "vcmpequh", V128, PLAIN},
    {ANVIL_OP_CMP_EQ, 32, INT, L, VSX, 1, "vcmpequw", V128, PLAIN},
    {ANVIL_OP_CMP_EQ, 64, INT, L, P8, 1, "vcmpequd", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 8, INT, L, VSX, 2, "vcmpequb", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 16, INT, L, VSX, 2, "vcmpequh", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 32, INT, L, VSX, 2, "vcmpequw", V128, PLAIN},
    {ANVIL_OP_CMP_NE, 64, INT, L, P8, 2, "vcmpequd", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 8, INT, L, VSX, 1, "vcmpgtsb", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 16, INT, L, VSX, 1, "vcmpgtsh", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 32, INT, L, VSX, 1, "vcmpgtsw", V128, PLAIN},
    {ANVIL_OP_CMP_GT, 64, INT, L, P8, 1, "vcmpgtsd", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 8, INT, L, VSX, 1, "vcmpgtsb", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 16, INT, L, VSX, 1, "vcmpgtsh", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 32, INT, L, VSX, 1, "vcmpgtsw", V128, PLAIN},
    {ANVIL_OP_CMP_LT, 64, INT, L, P8, 1, "vcmpgtsd", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 8, INT, L, VSX, 2, "vcmpgtsb", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 16, INT, L, VSX, 2, "vcmpgtsh", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 32, INT, L, VSX, 2, "vcmpgtsw", V128, PLAIN},
    {ANVIL_OP_CMP_GE, 64, INT, L, P8, 2, "vcmpgtsd", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 8, INT, L, VSX, 2, "vcmpgtsb", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 16, INT, L, VSX, 2, "vcmpgtsh", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 32, INT, L, VSX, 2, "vcmpgtsw", V128, PLAIN},
    {ANVIL_OP_CMP_LE, 64, INT, L, P8, 2, "vcmpgtsd", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 8, INT, L, VSX, 1, "vcmpgtub", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 16, INT, L, VSX, 1, "vcmpgtuh", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 32, INT, L, VSX, 1, "vcmpgtuw", V128, PLAIN},
    {ANVIL_OP_CMP_UGT, 64, INT, L, P8, 1, "vcmpgtud", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 8, INT, L, VSX, 1, "vcmpgtub", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 16, INT, L, VSX, 1, "vcmpgtuh", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 32, INT, L, VSX, 1, "vcmpgtuw", V128, PLAIN},
    {ANVIL_OP_CMP_ULT, 64, INT, L, P8, 1, "vcmpgtud", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 8, INT, L, VSX, 2, "vcmpgtub", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 16, INT, L, VSX, 2, "vcmpgtuh", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 32, INT, L, VSX, 2, "vcmpgtuw", V128, PLAIN},
    {ANVIL_OP_CMP_UGE, 64, INT, L, P8, 2, "vcmpgtud", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 8, INT, L, VSX, 2, "vcmpgtub", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 16, INT, L, VSX, 2, "vcmpgtuh", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 32, INT, L, VSX, 2, "vcmpgtuw", V128, PLAIN},
    {ANVIL_OP_CMP_ULE, 64, INT, L, P8, 2, "vcmpgtud", V128, PLAIN},
    {ANVIL_OP_FCMP, 32, FP, L, VSX, 2, "xvcmp*sp", V128, VSR},
    {ANVIL_OP_FCMP, 64, FP, L, VSX, 2, "xvcmp*dp", V128, VSR},

    {ANVIL_OP_SELECT, 0, ANY, L, VSX, 1, "xxsel", V128, VSR},

    /* Narrow lanes summed into wider accumulator lanes (lane width is the
     * accumulator's) by the form each row names (one vector's vsum4 group
     * sums never saturate), then a wrapping add.  Doubleword accumulators
     * (POWER8) unpack words with their signs (the sums of narrower lanes
     * are never negative when unsigned). */
    {ANVIL_OP_ACCUM_ZEXT, 16, INT, W2, VSX, 4, "vmuleub", V128, PRODUCTS},
    {ANVIL_OP_ACCUM_SEXT, 16, INT, W2, VSX, 4, "vmulesb", V128, PRODUCTS},
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W4, VSX, 3, "vsum4ubs", V128, GROUPS},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W4, VSX, 3, "vsum4sbs", V128, GROUPS},
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W2, VSX, 4, "vmuleuh", V128, PRODUCTS},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W2, VSX, 3, "vsum4shs", V128, GROUPS},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W2, P8, 5, "vmrghw", V128, WORDS},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W2, P8, 4, "vupkhsw", V128, WORDS},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W4, P8, 8, "vmuleuh", V128, PRODUCTS},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W4, P8, 6, "vsum4shs", V128, GROUPS},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W8, P8, 6, "vsum4ubs", V128, GROUPS},
    {ANVIL_OP_ACCUM_SEXT, 64, INT, W8, P8, 6, "vsum4sbs", V128, GROUPS},
    /* Products of narrow lanes summed into word lanes with the
     * accumulator, modulo 2^32: vmsumshm/vmsumuhm (halfwords), vmsumubm
     * (unsigned bytes), vmsummbm (its first operand's signed bytes by the
     * second's unsigned ones). */
    {ANVIL_OP_DOT_SEXT, 32, INT, W2, VSX, 1, "vmsumshm", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 32, INT, W2, VSX, 1, "vmsumuhm", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT, 32, INT, W4, VSX, 1, "vmsumubm", V128, PLAIN},
    {ANVIL_OP_DOT_ZEXT_SEXT, 32, INT, W4, VSX, 1, "vmsummbm", V128, PLAIN},

    {ANVIL_OP_FNEG, 32, FP, L, VSX, 1, "xvnegsp", V128, VSR},
    {ANVIL_OP_FNEG, 64, FP, L, VSX, 1, "xvnegdp", V128, VSR},
    {ANVIL_OP_FABS, 32, FP, L, VSX, 1, "xvabssp", V128, VSR},
    {ANVIL_OP_FABS, 64, FP, L, VSX, 1, "xvabsdp", V128, VSR},
    /* Integer minimum and maximum; doublewords since POWER8. */
    {ANVIL_OP_SMIN, 8, INT, L, VSX, 1, "vminsb", V128, PLAIN},
    {ANVIL_OP_SMIN, 16, INT, L, VSX, 1, "vminsh", V128, PLAIN},
    {ANVIL_OP_SMIN, 32, INT, L, VSX, 1, "vminsw", V128, PLAIN},
    {ANVIL_OP_SMIN, 64, INT, L, P8, 1, "vminsd", V128, PLAIN},
    {ANVIL_OP_SMAX, 8, INT, L, VSX, 1, "vmaxsb", V128, PLAIN},
    {ANVIL_OP_SMAX, 16, INT, L, VSX, 1, "vmaxsh", V128, PLAIN},
    {ANVIL_OP_SMAX, 32, INT, L, VSX, 1, "vmaxsw", V128, PLAIN},
    {ANVIL_OP_SMAX, 64, INT, L, P8, 1, "vmaxsd", V128, PLAIN},
    {ANVIL_OP_UMIN, 8, INT, L, VSX, 1, "vminub", V128, PLAIN},
    {ANVIL_OP_UMIN, 16, INT, L, VSX, 1, "vminuh", V128, PLAIN},
    {ANVIL_OP_UMIN, 32, INT, L, VSX, 1, "vminuw", V128, PLAIN},
    {ANVIL_OP_UMIN, 64, INT, L, P8, 1, "vminud", V128, PLAIN},
    {ANVIL_OP_UMAX, 8, INT, L, VSX, 1, "vmaxub", V128, PLAIN},
    {ANVIL_OP_UMAX, 16, INT, L, VSX, 1, "vmaxuh", V128, PLAIN},
    {ANVIL_OP_UMAX, 32, INT, L, VSX, 1, "vmaxuw", V128, PLAIN},
    {ANVIL_OP_UMAX, 64, INT, L, P8, 1, "vmaxud", V128, PLAIN},

    /* Lane conversions (the lane width is the result's), in place between
     * lanes of one width. */
    {ANVIL_OP_SITOFP, 32, FP, L, VSX, 1, "xvcvsxwsp", V128, VSR},
    {ANVIL_OP_SITOFP, 64, FP, L, VSX, 1, "xvcvsxddp", V128, VSR},
    {ANVIL_OP_UITOFP, 32, FP, L, VSX, 1, "xvcvuxwsp", V128, VSR},
    {ANVIL_OP_UITOFP, 64, FP, L, VSX, 1, "xvcvuxddp", V128, VSR},
    {ANVIL_OP_FPTOSI, 32, INT, L, VSX, 1, "xvcvspsxws", V128, VSR},
    {ANVIL_OP_FPTOSI, 64, INT, L, VSX, 1, "xvcvdpsxds", V128, VSR},
    {ANVIL_OP_FPTOUI, 32, INT, L, VSX, 1, "xvcvspuxws", V128, VSR},
    {ANVIL_OP_FPTOUI, 64, INT, L, VSX, 1, "xvcvdpuxds", V128, VSR},
    /* Widening, in big-endian element order (the first half is the high
     * one): integers unpack (signed) or merge with zero (unsigned); word
     * conversions read words 0 and 2, which a merge of the half with
     * itself provides.  Little-endian swaps the result's doublewords. */
    {ANVIL_OP_SEXT, 16, INT, WL, VSX, 1, "vupkhsb", V128, PLAIN},
    {ANVIL_OP_SEXT, 16, INT, WH, VSX, 1, "vupklsb", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WL, VSX, 1, "vupkhsh", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WH, VSX, 1, "vupklsh", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WL, P8, 1, "vupkhsw", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WH, P8, 1, "vupklsw", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WL, VSX, 2, "vmrghb", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WH, VSX, 2, "vmrglb", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WL, VSX, 2, "vmrghh", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WH, VSX, 2, "vmrglh", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WL, VSX, 2, "vmrghw", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WH, VSX, 2, "vmrglw", V128, PLAIN},
    {ANVIL_OP_FPEXT, 64, FP, WL, VSX, 2, "xvcvspdp", V128, VSR},
    {ANVIL_OP_FPEXT, 64, FP, WH, VSX, 2, "xvcvspdp", V128, VSR},
    {ANVIL_OP_SITOFP, 64, FP, WL, VSX, 2, "xvcvsxwdp", V128, VSR},
    {ANVIL_OP_SITOFP, 64, FP, WH, VSX, 2, "xvcvsxwdp", V128, VSR},
    {ANVIL_OP_UITOFP, 64, FP, WL, VSX, 2, "xvcvuxwdp", V128, VSR},
    {ANVIL_OP_UITOFP, 64, FP, WH, VSX, 2, "xvcvuxwdp", V128, VSR},
    {ANVIL_OP_FPTOSI, 64, INT, WL, VSX, 2, "xvcvspsxds", V128, VSR},
    {ANVIL_OP_FPTOSI, 64, INT, WH, VSX, 2, "xvcvspsxds", V128, VSR},
    {ANVIL_OP_FPTOUI, 64, INT, WL, VSX, 2, "xvcvspuxds", V128, VSR},
    {ANVIL_OP_FPTOUI, 64, INT, WH, VSX, 2, "xvcvspuxds", V128, VSR},
    /* Narrowing: the modular packs (little-endian swaps each input's
     * doublewords first); doublewords to words convert into words 0 and 2
     * of the even and odd doublewords' vectors, which vmrgew joins. */
    {ANVIL_OP_TRUNC, 8, INT, N, VSX, 1, "vpkuhum", V128, PLAIN},
    {ANVIL_OP_TRUNC, 16, INT, N, VSX, 1, "vpkuwum", V128, PLAIN},
    {ANVIL_OP_TRUNC, 32, INT, N, P8, 1, "vpkudum", V128, PLAIN},
    {ANVIL_OP_FPTRUNC, 32, FP, N, P8, 5, "xvcvdpsp", V128, VSR},
    {ANVIL_OP_SITOFP, 32, FP, N, P8, 5, "xvcvsxdsp", V128, VSR},
    {ANVIL_OP_UITOFP, 32, FP, N, P8, 5, "xvcvuxdsp", V128, VSR},
    {ANVIL_OP_FPTOSI, 32, INT, N, P8, 5, "xvcvdpsxws", V128, VSR},
    {ANVIL_OP_FPTOUI, 32, INT, N, P8, 5, "xvcvdpuxws", V128, VSR},

    /* 64-bit mode only (G64): these work on whole doubleword general
     * registers, of which 32-bit code keeps the low words. */
    {ANVIL_OP_SPLAT, 64, INT, L, P8_MOVE | G64, 2, "xxpermdi", V128, VSR},
    /* Doublewords folded with xxlor, moved out (mfvsrd), then folded in a
     * general register.  Cost of the lane-mask form every vectorized test
     * uses. */
    {ANVIL_OP_REDUCE_OR, 0, INT, L, P8_MOVE | G64, 2, "xxlor", V128, VSR},
    /* Reductions rotate the whole vector and combine (xxpermdi, then
     * vsldoi by 4, 2, 1 bytes), so every lane ends with the result and the
     * moved-out doubleword holds it on either endianness. */
    {ANVIL_OP_REDUCE_ADD, 8, INT, L, P8_MOVE | G64, 5, "vaddubm", V128, PLAIN},
    {ANVIL_OP_REDUCE_ADD, 16, INT, L, P8_MOVE | G64, 4, "vadduhm", V128, PLAIN},
    {ANVIL_OP_REDUCE_ADD, 32, INT, L, P8_MOVE | G64, 3, "vadduwm", V128, PLAIN},
    {ANVIL_OP_REDUCE_ADD, 64, INT, L, P8_MOVE | G64, 2, "vaddudm", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 8, INT, L, P8_MOVE | G64, 5, "vmaxsb", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 16, INT, L, P8_MOVE | G64, 4, "vmaxsh", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 32, INT, L, P8_MOVE | G64, 3, "vmaxsw", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMAX, 64, INT, L, P8_MOVE | G64, 2, "vmaxsd", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 8, INT, L, P8_MOVE | G64, 5, "vminsb", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 16, INT, L, P8_MOVE | G64, 4, "vminsh", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 32, INT, L, P8_MOVE | G64, 3, "vminsw", V128, PLAIN},
    {ANVIL_OP_REDUCE_SMIN, 64, INT, L, P8_MOVE | G64, 2, "vminsd", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 8, INT, L, P8_MOVE | G64, 5, "vmaxub", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 16, INT, L, P8_MOVE | G64, 4, "vmaxuh", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 32, INT, L, P8_MOVE | G64, 3, "vmaxuw", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMAX, 64, INT, L, P8_MOVE | G64, 2, "vmaxud", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 8, INT, L, P8_MOVE | G64, 5, "vminub", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 16, INT, L, P8_MOVE | G64, 4, "vminuh", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 32, INT, L, P8_MOVE | G64, 3, "vminuw", V128, PLAIN},
    {ANVIL_OP_REDUCE_UMIN, 64, INT, L, P8_MOVE | G64, 2, "vminud", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 8, INT, L, P8_MOVE | G64, 5, "vand", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 16, INT, L, P8_MOVE | G64, 4, "vand", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 32, INT, L, P8_MOVE | G64, 3, "vand", V128, PLAIN},
    {ANVIL_OP_REDUCE_AND, 64, INT, L, P8_MOVE | G64, 2, "vand", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 8, INT, L, P8_MOVE | G64, 5, "vxor", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 16, INT, L, P8_MOVE | G64, 4, "vxor", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 32, INT, L, P8_MOVE | G64, 3, "vxor", V128, PLAIN},
    {ANVIL_OP_REDUCE_XOR, 64, INT, L, P8_MOVE | G64, 2, "vxor", V128, PLAIN},
    {ANVIL_OP_REDUCE_MUL, 16, INT, L, P8_MOVE | G64, 8, "vmladduhm", V128, PLAIN},
    {ANVIL_OP_REDUCE_MUL, 32, INT, L, P8_MOVE | G64, 5, "vmuluwm", V128, PLAIN},
    {ANVIL_OP_REDUCE_FADD, 32, FP, L, P8 | G64, 3, "xvaddsp", V128, VSR},
    {ANVIL_OP_REDUCE_FADD, 64, FP, L, P8 | G64, 2, "xvadddp", V128, VSR},
    {ANVIL_OP_UMULH, 64, INT, S, G64, 2, "mulhdu", 0, PLAIN},
    {ANVIL_OP_SMULH, 64, INT, S, G64, 2, "mulhd", 0, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, S, G64, 1, "rotld", 0, PLAIN},
    {ANVIL_OP_ABS, 64, INT, S, G64, 3, "sradi", 0, PLAIN},
    {ANVIL_OP_CTLZ, 64, INT, S, G64, 1, "cntlzd", 0, PLAIN},
    {ANVIL_OP_CTTZ, 64, INT, S, ISA300 | G64, 1, "cnttzd", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, POPCNTD | G64, 1, "popcntd", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, POPCNTB | G64, 5, "popcntb", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, S, ISA310 | G64, 1, "brd", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, LD, LDBRX | G64, 1, "ldbrx", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, ST, LDBRX | G64, 1, "stdbrx", 0, PLAIN},
    /* The first `count` lanes (UNIFORM: the count in a general register):
     * lxvl/stxvl take the byte length in their length register's top byte,
     * which the printer shifts it into.  Bytes past the length neither fault
     * nor are written, and load as zero.  The printer swaps little-endian
     * doublewords between the element order of these and the lxvd2x one. */
    {ANVIL_OP_MASKED_LOAD, 0, ANY, U, P9 | G64, 2, "lxvl", V128, VSR},
    {ANVIL_OP_MASKED_STORE, 0, ANY, U, P9 | G64, 2, "stxvl", V128, VSR},
};

const size_t ppc_vector_isa_count = sizeof(ppc_vector_isa) / sizeof(ppc_vector_isa[0]);

unsigned anvil_ppc_backend_vector_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    return anvil_vector_isa_cost(ppc_vector_isa, ppc_vector_isa_count, be->ctx, operation, type, shape);
}

size_t anvil_ppc_backend_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element)
{
    return anvil_vector_isa_widest_bytes(ppc_vector_isa, ppc_vector_isa_count, be->ctx, element);
}
