/* x86 vector instructions (SSE through SSE4.2, AVX, AVX2, FMA3) as data:
 * the i386 and x86-64 cost hooks, MIR legality and the shared printer
 * (asm/x86_sse_vector.c) all read this table.  A lane row covers 128-bit
 * vectors with its SSE features, most with a second row for 256-bit ones
 * with AVX (FP lanes) or AVX2 (integer lanes, and fneg/fabs, whose masks
 * are integer lanes); the lane widenings and narrowings stay at 128 bits.
 * With AVX every row prints in its VEX form, and with the AVX-512 forms
 * (X86_EVEX_FEATURES) in its EVEX one where an operand is a register only
 * EVEX reaches (xmm16 to xmm31 and their ymm forms); the EVEX rows add what
 * AVX-512 gives at 128 and 256 bits (512-bit rows: doc/REVIEW.md V1).  The
 * scalar rows on general registers (rotates, MULH, bit counts, byte swaps)
 * are x86-64's; i386 prices its scalar operations in x86_32_scalar.c. */
#include "asm/x86_sse_vector.h"
#include "../common/mir_legal.h"

#define SSE ANVIL_FEATURE_X86_SSE
#define SSE2 ANVIL_FEATURE_X86_SSE2
#define SSSE3 ANVIL_FEATURE_X86_SSSE3
#define SSE41 ANVIL_FEATURE_X86_SSE41
#define SSE42 ANVIL_FEATURE_X86_SSE42
#define AVX ANVIL_FEATURE_X86_AVX
#define AVX2 ANVIL_FEATURE_X86_AVX2
#define FMA3 X86_FMA3_FEATURES
#define POPCNT ANVIL_FEATURE_X86_POPCNT
#define LZCNT ANVIL_FEATURE_X86_LZCNT
#define BMI1 ANVIL_FEATURE_X86_BMI1
#define MOVBE ANVIL_FEATURE_X86_MOVBE
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE
#define PLAIN ANVIL_VECTOR_FORM_PLAIN
#define HALVES X86_FORM_SUM_HALVES
#define ABSOLUTE X86_FORM_SUM_ABSOLUTE_DIFFERENCES
#define MADD_WORDS X86_FORM_MULTIPLY_ADD_WORDS
#define MADD_BYTES X86_FORM_MULTIPLY_ADD_BYTES
#define EXTEND X86_FORM_EXTEND_DWORDS
#define INTERLEAVE X86_FORM_INTERLEAVE_DWORDS
#define L ANVIL_VECTOR_SHAPE_LANES
#define U ANVIL_VECTOR_SHAPE_UNIFORM
#define W2 ANVIL_VECTOR_SHAPE_WIDEN2
#define W4 ANVIL_VECTOR_SHAPE_WIDEN4
#define W8 ANVIL_VECTOR_SHAPE_WIDEN8
#define WL ANVIL_VECTOR_SHAPE_WIDEN_LOW
#define WH ANVIL_VECTOR_SHAPE_WIDEN_HIGH
#define N ANVIL_VECTOR_SHAPE_NARROW
#define INT ANVIL_VECTOR_LANES_INT
#define FP ANVIL_VECTOR_LANES_FP
#define ANY ANVIL_VECTOR_LANES_ANY
#define EVEX X86_EVEX_FEATURES
#define V128 ANVIL_MIR_WIDTH(128)
#define V256 ANVIL_MIR_WIDTH(256)
/* The widths of the AVX-512 rows. */
#define VEVEX (V128 | V256)

/* An FP lane row at 128 bits, and its VEX.256 form (AVX). */
#define FP_ROWS(op, bits, features, cost, mnemonic) \
    {op, bits, FP, L, features, cost, mnemonic, V128, PLAIN}, {op, bits, FP, L, (features) | AVX, cost, mnemonic, V256, PLAIN}
/* An integer lane row at 128 bits, and its VEX.256 form (AVX2), printed
 * as `form` says. */
#define INT_FORM_ROWS(op, bits, shape, features, cost, mnemonic, form) \
    {op, bits, INT, shape, features, cost, mnemonic, V128, form}, {op, bits, INT, shape, (features) | AVX2, cost, mnemonic, V256, form}
#define INT_ROWS(op, bits, shape, features, cost, mnemonic) INT_FORM_ROWS(op, bits, shape, features, cost, mnemonic, PLAIN)
/* Reductions: at 256 bits the upper half is extracted and folded first. */
#define FP_REDUCE_ROWS(op, bits, features, cost, mnemonic) \
    {op, bits, FP, L, features, cost, mnemonic, V128, PLAIN}, {op, bits, FP, L, (features) | AVX, (cost) + 1, mnemonic, V256, PLAIN}
#define INT_REDUCE_ROWS(op, bits, features, cost, mnemonic) \
    {op, bits, INT, L, features, cost, mnemonic, V128, PLAIN}, {op, bits, INT, L, (features) | AVX2, (cost) + 1, mnemonic, V256, PLAIN}

const anvil_vector_isa_t x86_sse_isa[] = {
    {ANVIL_OP_LOAD, 0, ANY, L, SSE2, 1, "movups", V128, PLAIN},
    {ANVIL_OP_LOAD, 0, FP, L, AVX, 1, "movups", V256, PLAIN},
    {ANVIL_OP_LOAD, 0, INT, L, AVX2, 1, "movups", V256, PLAIN},
    {ANVIL_OP_STORE, 0, ANY, L, SSE2, 1, "movups", V128, PLAIN},
    {ANVIL_OP_STORE, 0, FP, L, AVX, 1, "movups", V256, PLAIN},
    {ANVIL_OP_STORE, 0, INT, L, AVX2, 1, "movups", V256, PLAIN},
    /* Masked accesses under a lane mask (each lane's sign bit): a lane
     * that is off neither faults nor is written, and loads as zero (Intel's
     * manual; AMD's leaves a fault on such a lane to the implementation,
     * and ANVIL, as clang and GCC, takes the AMD cores as not faulting).  AVX's
     * FP forms move any 32- or 64-bit lanes; there are none of 8 or 16
     * bits.  Costs as Haswell and Skylake run them (x86_tuning prices the
     * models where a masked store is microcoded). */
    {ANVIL_OP_MASKED_LOAD, 32, ANY, L, AVX, 2, "vmaskmovps", V128 | V256, PLAIN},
    {ANVIL_OP_MASKED_LOAD, 64, ANY, L, AVX, 2, "vmaskmovpd", V128 | V256, PLAIN},
    {ANVIL_OP_MASKED_STORE, 32, ANY, L, AVX, 3, "vmaskmovps", V128 | V256, PLAIN},
    {ANVIL_OP_MASKED_STORE, 64, ANY, L, AVX, 3, "vmaskmovpd", V128 | V256, PLAIN},

    FP_ROWS(ANVIL_OP_FADD, 32, SSE, 1, "addps"),
    FP_ROWS(ANVIL_OP_FADD, 64, SSE2, 1, "addpd"),
    FP_ROWS(ANVIL_OP_FSUB, 32, SSE, 1, "subps"),
    FP_ROWS(ANVIL_OP_FSUB, 64, SSE2, 1, "subpd"),
    FP_ROWS(ANVIL_OP_FMUL, 32, SSE, 1, "mulps"),
    FP_ROWS(ANVIL_OP_FMUL, 64, SSE2, 1, "mulpd"),
    FP_ROWS(ANVIL_OP_FDIV, 32, SSE, 4, "divps"),
    FP_ROWS(ANVIL_OP_FDIV, 64, SSE2, 4, "divpd"),
    /* a * b + c, VEX encoded only.  The printer picks the 132, 213 or 231
     * form from the register assignment and a folded load (sse_fma); the
     * names here say which instruction the row prices. */
    {ANVIL_OP_FMA, 32, FP, L, FMA3, 1, "vfmadd231ps", V128 | V256, X86_FORM_FMA3},
    {ANVIL_OP_FMA, 64, FP, L, FMA3, 1, "vfmadd231pd", V128 | V256, X86_FORM_FMA3},
    X86_FMA3_SCALAR_ROWS,
    /* Square roots cost about a divide. */
    FP_ROWS(ANVIL_OP_FSQRT, 32, SSE, 4, "sqrtps"),
    FP_ROWS(ANVIL_OP_FSQRT, 64, SSE2, 4, "sqrtpd"),
    {ANVIL_OP_FSQRT, 32, FP, S, SSE, 4, "sqrtss", 0, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, S, SSE2, 4, "sqrtsd", 0, PLAIN},
    /* Rotates: by an immediate, or by CL (an emitter temporary). */
    {ANVIL_OP_ROTL, 32, INT, S, 0, 1, "roll", 0, PLAIN},
    {ANVIL_OP_ROTL, 64, INT, S, 0, 1, "rolq", 0, PLAIN},
    /* |x|: mov, neg, cmovs (x86_gas_emit_abs). */
    {ANVIL_OP_ABS, 32, INT, S, 0, 3, "cmovsl", 0, PLAIN},
    {ANVIL_OP_ABS, 64, INT, S, 0, 3, "cmovsq", 0, PLAIN},
    /* High half of a product: one-operand mul/imul into rdx:rax. */
    {ANVIL_OP_UMULH, 32, INT, S, 0, 3, "mull", 0, PLAIN},
    {ANVIL_OP_UMULH, 64, INT, S, 0, 3, "mulq", 0, PLAIN},
    {ANVIL_OP_SMULH, 32, INT, S, 0, 3, "imull", 0, PLAIN},
    {ANVIL_OP_SMULH, 64, INT, S, 0, 3, "imulq", 0, PLAIN},
    /* Bit counts: popcnt, lzcnt and tzcnt where the CPU has them, else bsr
     * and bsf with zero's count moved in by cmov from a printer temporary
     * (x86_gas_emit_bit_operation).  Byte swaps in a register or, with
     * movbe, folded into a load or a store. */
    {ANVIL_OP_CTPOP, 32, INT, S, POPCNT, 1, "popcntl", 0, PLAIN},
    {ANVIL_OP_CTPOP, 64, INT, S, POPCNT, 1, "popcntq", 0, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, S, LZCNT, 1, "lzcntl", 0, PLAIN},
    {ANVIL_OP_CTLZ, 64, INT, S, LZCNT, 1, "lzcntq", 0, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, S, 0, 4, "bsrl", 0, PLAIN},
    {ANVIL_OP_CTLZ, 64, INT, S, 0, 4, "bsrq", 0, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, S, BMI1, 1, "tzcntl", 0, PLAIN},
    {ANVIL_OP_CTTZ, 64, INT, S, BMI1, 1, "tzcntq", 0, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, S, 0, 3, "bsfl", 0, PLAIN},
    {ANVIL_OP_CTTZ, 64, INT, S, 0, 3, "bsfq", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, 0, 1, "bswapl", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, S, 0, 1, "bswapq", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, LD, MOVBE, 1, "movbel", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, LD, MOVBE, 1, "movbeq", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, ST, MOVBE, 1, "movbel", 0, PLAIN},
    {ANVIL_OP_BSWAP, 64, INT, ST, MOVBE, 1, "movbeq", 0, PLAIN},

    /* Broadcasts; an integer lane moves from its GPR first.  AVX2
     * broadcasts from a register; AVX shuffles the low half and copies it
     * into the upper one; SSE shuffles, narrow integer lanes widened to a
     * dword first.  The printer spells the VEX ones for the lane and vector
     * width (sse_splat); their names here say what the row prices. */
    {ANVIL_OP_SPLAT, 32, FP, L, AVX2, 1, "vbroadcastss", V128 | V256, PLAIN},
    {ANVIL_OP_SPLAT, 64, FP, L, AVX2, 1, "vbroadcastsd", V128 | V256, PLAIN},
    {ANVIL_OP_SPLAT, 32, FP, L, AVX, 2, "vpermilps", V256, PLAIN},
    {ANVIL_OP_SPLAT, 64, FP, L, AVX, 2, "vmovddup", V256, PLAIN},
    {ANVIL_OP_SPLAT, 8, INT, L, AVX2, 2, "vpbroadcastb", V128 | V256, PLAIN},
    {ANVIL_OP_SPLAT, 16, INT, L, AVX2, 2, "vpbroadcastw", V128 | V256, PLAIN},
    {ANVIL_OP_SPLAT, 32, INT, L, AVX2, 2, "vpbroadcastd", V128 | V256, PLAIN},
    {ANVIL_OP_SPLAT, 64, INT, L, AVX2, 2, "vpbroadcastq", V128 | V256, PLAIN},
    {ANVIL_OP_SPLAT, 32, FP, L, SSE, 1, "shufps", V128, PLAIN},
    {ANVIL_OP_SPLAT, 64, FP, L, SSE2, 1, "unpcklpd", V128, PLAIN},
    {ANVIL_OP_SPLAT, 8, INT, L, SSE2, 3, "punpcklbw", V128, PLAIN},
    {ANVIL_OP_SPLAT, 16, INT, L, SSE2, 2, "pshuflw", V128, PLAIN},
    {ANVIL_OP_SPLAT, 32, INT, L, SSE2, 2, "pshufd", V128, PLAIN},
    {ANVIL_OP_SPLAT, 64, INT, L, SSE2, 2, "punpcklqdq", V128, PLAIN},

    INT_ROWS(ANVIL_OP_ADD, 8, L, SSE2, 1, "paddb"),
    INT_ROWS(ANVIL_OP_ADD, 16, L, SSE2, 1, "paddw"),
    INT_ROWS(ANVIL_OP_ADD, 32, L, SSE2, 1, "paddd"),
    INT_ROWS(ANVIL_OP_ADD, 64, L, SSE2, 1, "paddq"),
    INT_ROWS(ANVIL_OP_SUB, 8, L, SSE2, 1, "psubb"),
    INT_ROWS(ANVIL_OP_SUB, 16, L, SSE2, 1, "psubw"),
    INT_ROWS(ANVIL_OP_SUB, 32, L, SSE2, 1, "psubd"),
    INT_ROWS(ANVIL_OP_SUB, 64, L, SSE2, 1, "psubq"),
    /* No 64-bit lanes before AVX-512. */
    INT_ROWS(ANVIL_OP_ABS, 8, L, SSSE3, 1, "pabsb"),
    INT_ROWS(ANVIL_OP_ABS, 16, L, SSSE3, 1, "pabsw"),
    INT_ROWS(ANVIL_OP_ABS, 32, L, SSSE3, 1, "pabsd"),
    INT_ROWS(ANVIL_OP_MUL, 16, L, SSE2, 1, "pmullw"),
    INT_ROWS(ANVIL_OP_MUL, 32, L, SSE41, 2, "pmulld"),
    /* Three micro-operations on the Intel cores, one on Zen 4. */
    {ANVIL_OP_MUL, 64, INT, L, EVEX, 3, "pmullq", VEVEX, PLAIN},
    /* Saturating byte and word arithmetic. */
    INT_ROWS(ANVIL_OP_ADD_SAT_U, 8, L, SSE2, 1, "paddusb"),
    INT_ROWS(ANVIL_OP_ADD_SAT_U, 16, L, SSE2, 1, "paddusw"),
    INT_ROWS(ANVIL_OP_ADD_SAT_S, 8, L, SSE2, 1, "paddsb"),
    INT_ROWS(ANVIL_OP_ADD_SAT_S, 16, L, SSE2, 1, "paddsw"),
    INT_ROWS(ANVIL_OP_SUB_SAT_U, 8, L, SSE2, 1, "psubusb"),
    INT_ROWS(ANVIL_OP_SUB_SAT_U, 16, L, SSE2, 1, "psubusw"),
    INT_ROWS(ANVIL_OP_SUB_SAT_S, 8, L, SSE2, 1, "psubsb"),
    INT_ROWS(ANVIL_OP_SUB_SAT_S, 16, L, SSE2, 1, "psubsw"),
    INT_ROWS(ANVIL_OP_AND, 0, L, SSE2, 1, "pand"),
    INT_ROWS(ANVIL_OP_OR, 0, L, SSE2, 1, "por"),
    INT_ROWS(ANVIL_OP_XOR, 0, L, SSE2, 1, "pxor"),

    /* AVX2 shifts each lane by its own count (VEX only: the printer adds
     * the v); a count of the lane width or more is undefined in the IR. */
    {ANVIL_OP_SHL, 32, INT, L, AVX2, 1, "psllvd", V128 | V256, PLAIN},
    {ANVIL_OP_SHL, 64, INT, L, AVX2, 1, "psllvq", V128 | V256, PLAIN},
    {ANVIL_OP_SHR, 32, INT, L, AVX2, 1, "psrlvd", V128 | V256, PLAIN},
    {ANVIL_OP_SHR, 64, INT, L, AVX2, 1, "psrlvq", V128 | V256, PLAIN},
    {ANVIL_OP_SAR, 32, INT, L, AVX2, 1, "psravd", V128 | V256, PLAIN},
    {ANVIL_OP_SAR, 64, INT, L, EVEX, 1, "psravq", VEVEX, PLAIN},

    /* SSE shifts take one count for every lane (no byte shifts, no 64-bit
     * arithmetic shift before AVX-512). */
    INT_ROWS(ANVIL_OP_SHL, 16, U, SSE2, 1, "psllw"),
    INT_ROWS(ANVIL_OP_SHL, 32, U, SSE2, 1, "pslld"),
    INT_ROWS(ANVIL_OP_SHL, 64, U, SSE2, 1, "psllq"),
    INT_ROWS(ANVIL_OP_SHR, 16, U, SSE2, 1, "psrlw"),
    INT_ROWS(ANVIL_OP_SHR, 32, U, SSE2, 1, "psrld"),
    INT_ROWS(ANVIL_OP_SHR, 64, U, SSE2, 1, "psrlq"),
    INT_ROWS(ANVIL_OP_SAR, 16, U, SSE2, 1, "psraw"),
    INT_ROWS(ANVIL_OP_SAR, 32, U, SSE2, 1, "psrad"),
    {ANVIL_OP_SAR, 64, INT, U, EVEX, 1, "psraq", VEVEX, PLAIN},

    /* AVX-512 compares every predicate, signed or unsigned, into a mask
     * register in one instruction, which the printer expands into lanes
     * (sse_int_compare_evex); equality and signed greater-than keep their
     * one VEX instruction where the operands allow it. */
    {ANVIL_OP_CMP_NE, 0, INT, L, EVEX, 2, "vpcmp", VEVEX, PLAIN},
    {ANVIL_OP_CMP_GE, 0, INT, L, EVEX, 2, "vpcmp", VEVEX, PLAIN},
    {ANVIL_OP_CMP_LE, 0, INT, L, EVEX, 2, "vpcmp", VEVEX, PLAIN},
    {ANVIL_OP_CMP_ULE, 0, INT, L, EVEX, 2, "vpcmpu", VEVEX, PLAIN},
    {ANVIL_OP_CMP_UGE, 0, INT, L, EVEX, 2, "vpcmpu", VEVEX, PLAIN},
    {ANVIL_OP_CMP_UGT, 0, INT, L, EVEX, 2, "vpcmpu", VEVEX, PLAIN},
    {ANVIL_OP_CMP_ULT, 0, INT, L, EVEX, 2, "vpcmpu", VEVEX, PLAIN},

    /* Lane compares produce all-ones / zero masks.  The printer swaps
     * operands for < and <=, and complements (pxor with all ones) for !=,
     * >= and <=.  Unsigned order compares a lane with the unsigned max/min
     * of both: a <=u b is max(a, b) == b. */
    INT_ROWS(ANVIL_OP_CMP_EQ, 8, L, SSE2, 1, "pcmpeqb"),
    INT_ROWS(ANVIL_OP_CMP_EQ, 16, L, SSE2, 1, "pcmpeqw"),
    INT_ROWS(ANVIL_OP_CMP_EQ, 32, L, SSE2, 1, "pcmpeqd"),
    INT_ROWS(ANVIL_OP_CMP_EQ, 64, L, SSE41, 1, "pcmpeqq"),
    INT_ROWS(ANVIL_OP_CMP_NE, 8, L, SSE2, 2, "pcmpeqb"),
    INT_ROWS(ANVIL_OP_CMP_NE, 16, L, SSE2, 2, "pcmpeqw"),
    INT_ROWS(ANVIL_OP_CMP_NE, 32, L, SSE2, 2, "pcmpeqd"),
    INT_ROWS(ANVIL_OP_CMP_NE, 64, L, SSE41, 2, "pcmpeqq"),
    INT_ROWS(ANVIL_OP_CMP_GT, 8, L, SSE2, 1, "pcmpgtb"),
    INT_ROWS(ANVIL_OP_CMP_GT, 16, L, SSE2, 1, "pcmpgtw"),
    INT_ROWS(ANVIL_OP_CMP_GT, 32, L, SSE2, 1, "pcmpgtd"),
    INT_ROWS(ANVIL_OP_CMP_GT, 64, L, SSE42, 1, "pcmpgtq"),
    INT_ROWS(ANVIL_OP_CMP_LT, 8, L, SSE2, 1, "pcmpgtb"),
    INT_ROWS(ANVIL_OP_CMP_LT, 16, L, SSE2, 1, "pcmpgtw"),
    INT_ROWS(ANVIL_OP_CMP_LT, 32, L, SSE2, 1, "pcmpgtd"),
    INT_ROWS(ANVIL_OP_CMP_LT, 64, L, SSE42, 1, "pcmpgtq"),
    INT_ROWS(ANVIL_OP_CMP_GE, 8, L, SSE2, 2, "pcmpgtb"),
    INT_ROWS(ANVIL_OP_CMP_GE, 16, L, SSE2, 2, "pcmpgtw"),
    INT_ROWS(ANVIL_OP_CMP_GE, 32, L, SSE2, 2, "pcmpgtd"),
    INT_ROWS(ANVIL_OP_CMP_GE, 64, L, SSE42, 2, "pcmpgtq"),
    INT_ROWS(ANVIL_OP_CMP_LE, 8, L, SSE2, 2, "pcmpgtb"),
    INT_ROWS(ANVIL_OP_CMP_LE, 16, L, SSE2, 2, "pcmpgtw"),
    INT_ROWS(ANVIL_OP_CMP_LE, 32, L, SSE2, 2, "pcmpgtd"),
    INT_ROWS(ANVIL_OP_CMP_LE, 64, L, SSE42, 2, "pcmpgtq"),
    INT_ROWS(ANVIL_OP_CMP_ULE, 8, L, SSE2, 2, "pmaxub"),
    INT_ROWS(ANVIL_OP_CMP_ULE, 16, L, SSE41, 2, "pmaxuw"),
    INT_ROWS(ANVIL_OP_CMP_ULE, 32, L, SSE41, 2, "pmaxud"),
    INT_ROWS(ANVIL_OP_CMP_UGE, 8, L, SSE2, 2, "pminub"),
    INT_ROWS(ANVIL_OP_CMP_UGE, 16, L, SSE41, 2, "pminuw"),
    INT_ROWS(ANVIL_OP_CMP_UGE, 32, L, SSE41, 2, "pminud"),
    INT_ROWS(ANVIL_OP_CMP_UGT, 8, L, SSE2, 3, "pmaxub"),
    INT_ROWS(ANVIL_OP_CMP_UGT, 16, L, SSE41, 3, "pmaxuw"),
    INT_ROWS(ANVIL_OP_CMP_UGT, 32, L, SSE41, 3, "pmaxud"),
    INT_ROWS(ANVIL_OP_CMP_ULT, 8, L, SSE2, 3, "pminub"),
    INT_ROWS(ANVIL_OP_CMP_ULT, 16, L, SSE41, 3, "pminuw"),
    INT_ROWS(ANVIL_OP_CMP_ULT, 32, L, SSE41, 3, "pminud"),
    /* Every predicate: one cmpps/cmppd, or two for one/ueq; the VEX form
     * has all 32 predicates.  The result is an integer lane mask, so the
     * 256-bit form needs AVX2 (integer YMM values). */
    {ANVIL_OP_FCMP, 32, FP, L, AVX, 1, "cmpps", V128, PLAIN},
    {ANVIL_OP_FCMP, 64, FP, L, AVX, 1, "cmppd", V128, PLAIN},
    {ANVIL_OP_FCMP, 32, FP, L, AVX2, 1, "cmpps", V256, PLAIN},
    {ANVIL_OP_FCMP, 64, FP, L, AVX2, 1, "cmppd", V256, PLAIN},
    {ANVIL_OP_FCMP, 32, FP, L, SSE, 2, "cmpps", V128, PLAIN},
    {ANVIL_OP_FCMP, 64, FP, L, SSE2, 2, "cmppd", V128, PLAIN},

    /* One vpblendvb by the mask's bytes (VEX.256 needs AVX2), else
     * (mask & then) | (~mask & else). */
    {ANVIL_OP_SELECT, 0, ANY, L, AVX, 2, "vpblendvb", V128, PLAIN},
    {ANVIL_OP_SELECT, 0, ANY, L, AVX2, 2, "vpblendvb", V256, PLAIN},
    {ANVIL_OP_SELECT, 0, ANY, L, SSE2, 3, "pand", V128, PLAIN},

    /* Reductions fold halves (64, 32, 16, 8 bits) with the lane operation
     * named here.  REDUCE_OR's cost is that of a lane mask
     * (pmovmskb), the form every vectorized exit test uses. */
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_OR, 0, SSE2, 2, "por"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_ADD, 8, SSE2, 6, "paddb"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_ADD, 16, SSE2, 5, "paddw"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_ADD, 32, SSE2, 4, "paddd"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_ADD, 64, SSE2, 3, "paddq"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_AND, 8, SSE2, 6, "pand"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_AND, 16, SSE2, 5, "pand"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_AND, 32, SSE2, 4, "pand"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_AND, 64, SSE2, 3, "pand"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_XOR, 8, SSE2, 6, "pxor"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_XOR, 16, SSE2, 5, "pxor"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_XOR, 32, SSE2, 4, "pxor"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_XOR, 64, SSE2, 3, "pxor"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_MUL, 16, SSE2, 8, "pmullw"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_MUL, 32, SSE41, 8, "pmulld"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMAX, 64, EVEX, 3, "pmaxsq"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMIN, 64, EVEX, 3, "pminsq"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMAX, 64, EVEX, 3, "pmaxuq"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMIN, 64, EVEX, 3, "pminuq"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMAX, 8, SSE41, 6, "pmaxsb"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMAX, 16, SSE2, 5, "pmaxsw"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMAX, 32, SSE41, 4, "pmaxsd"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMIN, 8, SSE41, 6, "pminsb"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMIN, 16, SSE2, 5, "pminsw"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_SMIN, 32, SSE41, 4, "pminsd"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMAX, 8, SSE2, 6, "pmaxub"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMAX, 16, SSE41, 5, "pmaxuw"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMAX, 32, SSE41, 4, "pmaxud"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMIN, 8, SSE2, 6, "pminub"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMIN, 16, SSE41, 5, "pminuw"),
    INT_REDUCE_ROWS(ANVIL_OP_REDUCE_UMIN, 32, SSE41, 4, "pminud"),
    FP_REDUCE_ROWS(ANVIL_OP_REDUCE_FADD, 32, SSE, 4, "addps"),
    FP_REDUCE_ROWS(ANVIL_OP_REDUCE_FADD, 64, SSE2, 3, "addpd"),

    /* Narrow lanes summed into wider accumulator lanes (lane width is the
     * accumulator's), by the form each row names: the partial sums in a
     * temporary, then one add.  The small dword sums of lanes narrower
     * than 32 bits add by pairs into quadwords first.  The forms work within
     * each 128-bit half (the lane grouping is the target's), but EXTEND,
     * which takes a YMM's upper half by vextracti128. */
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 16, W2, SSE2, 5, "psrlw", HALVES),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 16, W2, SSE2, 5, "psraw", HALVES),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 32, W4, SSE2, 2, "psadbw", ABSOLUTE),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 64, W8, SSE2, 2, "psadbw", ABSOLUTE),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 32, W2, SSE2, 5, "psrld", HALVES),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 32, W2, SSE2, 3, "pmaddwd", MADD_WORDS),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 32, W4, SSSE3, 5, "pmaddubsw", MADD_BYTES),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 64, W2, SSE41, 3, "pmovzxdq", EXTEND),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 64, W2, SSE41, 3, "pmovsxdq", EXTEND),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 64, W2, SSE2, 5, "punpckldq", INTERLEAVE),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 64, W2, SSE2, 5, "punpckldq", INTERLEAVE),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_ZEXT, 64, W4, SSE2, 8, "psrld", HALVES),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 64, W4, SSE2, 7, "pmaddwd", MADD_WORDS),
    INT_FORM_ROWS(ANVIL_OP_ACCUM_SEXT, 64, W8, SSSE3, 9, "pmaddubsw", MADD_BYTES),
    /* Products of signed words summed in pairs into dwords (DOT_SEXT),
     * then added to the accumulator.  Bytes widen into words first (the
     * loop vectorizer's halved product). */
    INT_ROWS(ANVIL_OP_DOT_SEXT, 32, W2, SSE2, 2, "pmaddwd"),

    /* Sign operations against a mask the printer builds in the temp (with
     * integer instructions: AVX2 at 256 bits). */
    {ANVIL_OP_FNEG, 32, FP, L, SSE2, 2, "xorps", V128, PLAIN},
    {ANVIL_OP_FNEG, 64, FP, L, SSE2, 2, "xorpd", V128, PLAIN},
    {ANVIL_OP_FABS, 32, FP, L, SSE2, 2, "andps", V128, PLAIN},
    {ANVIL_OP_FABS, 64, FP, L, SSE2, 2, "andpd", V128, PLAIN},
    {ANVIL_OP_FNEG, 32, FP, L, SSE2 | AVX2, 2, "xorps", V256, PLAIN},
    {ANVIL_OP_FNEG, 64, FP, L, SSE2 | AVX2, 2, "xorpd", V256, PLAIN},
    {ANVIL_OP_FABS, 32, FP, L, SSE2 | AVX2, 2, "andps", V256, PLAIN},
    {ANVIL_OP_FABS, 64, FP, L, SSE2 | AVX2, 2, "andpd", V256, PLAIN},

    /* Integer minimum and maximum: words signed and bytes unsigned since
     * SSE2, the rest SSE4.1 (no quadword form before AVX-512). */
    INT_ROWS(ANVIL_OP_SMIN, 16, L, SSE2, 1, "pminsw"),
    INT_ROWS(ANVIL_OP_SMAX, 16, L, SSE2, 1, "pmaxsw"),
    INT_ROWS(ANVIL_OP_UMIN, 8, L, SSE2, 1, "pminub"),
    INT_ROWS(ANVIL_OP_UMAX, 8, L, SSE2, 1, "pmaxub"),
    INT_ROWS(ANVIL_OP_SMIN, 8, L, SSE41, 1, "pminsb"),
    INT_ROWS(ANVIL_OP_SMAX, 8, L, SSE41, 1, "pmaxsb"),
    INT_ROWS(ANVIL_OP_SMIN, 32, L, SSE41, 1, "pminsd"),
    INT_ROWS(ANVIL_OP_SMAX, 32, L, SSE41, 1, "pmaxsd"),
    INT_ROWS(ANVIL_OP_UMIN, 16, L, SSE41, 1, "pminuw"),
    INT_ROWS(ANVIL_OP_UMAX, 16, L, SSE41, 1, "pmaxuw"),
    INT_ROWS(ANVIL_OP_UMIN, 32, L, SSE41, 1, "pminud"),
    INT_ROWS(ANVIL_OP_UMAX, 32, L, SSE41, 1, "pmaxud"),

    /* Lane conversions (the lane width is the result's).  Dwords and
     * singles convert in place; the doubles of two lanes come from the low
     * half (the high one after pshufd) and narrow two at a time, the
     * second pair moved up with movlhps or punpcklqdq, at 128 bits only.
     * No unsigned or quadword conversion exists before AVX-512. */
    FP_ROWS(ANVIL_OP_SITOFP, 32, SSE2, 1, "cvtdq2ps"),
    {ANVIL_OP_FPTOSI, 32, INT, L, SSE2, 1, "cvttps2dq", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 32, INT, L, SSE2 | AVX, 1, "cvttps2dq", V256, PLAIN},
    {ANVIL_OP_FPEXT, 64, FP, WL, SSE2, 1, "cvtps2pd", V128, PLAIN},
    {ANVIL_OP_FPEXT, 64, FP, WH, SSE2, 2, "cvtps2pd", V128, PLAIN},
    {ANVIL_OP_SITOFP, 64, FP, WL, SSE2, 1, "cvtdq2pd", V128, PLAIN},
    {ANVIL_OP_SITOFP, 64, FP, WH, SSE2, 2, "cvtdq2pd", V128, PLAIN},
    {ANVIL_OP_FPTRUNC, 32, FP, N, SSE2, 3, "cvtpd2ps", V128, PLAIN},
    {ANVIL_OP_FPTOSI, 32, INT, N, SSE2, 3, "cvttpd2dq", V128, PLAIN},
    /* Widening: SSE4.1 extends the low half in one instruction; otherwise
     * the half interleaves with zero, or with itself and shifts right
     * arithmetically (dwords with their sign mask from psrad). */
    {ANVIL_OP_SEXT, 16, INT, WL, SSE41, 1, "pmovsxbw", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WL, SSE41, 1, "pmovsxwd", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WL, SSE41, 1, "pmovsxdq", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WL, SSE41, 1, "pmovzxbw", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WL, SSE41, 1, "pmovzxwd", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WL, SSE41, 1, "pmovzxdq", V128, PLAIN},
    {ANVIL_OP_SEXT, 16, INT, WL, SSE2, 2, "punpcklbw", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WL, SSE2, 2, "punpcklwd", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WL, SSE2, 3, "punpckldq", V128, PLAIN},
    {ANVIL_OP_SEXT, 16, INT, WH, SSE2, 2, "punpckhbw", V128, PLAIN},
    {ANVIL_OP_SEXT, 32, INT, WH, SSE2, 2, "punpckhwd", V128, PLAIN},
    {ANVIL_OP_SEXT, 64, INT, WH, SSE2, 3, "punpckhdq", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WL, SSE2, 2, "punpcklbw", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WL, SSE2, 2, "punpcklwd", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WL, SSE2, 2, "punpckldq", V128, PLAIN},
    {ANVIL_OP_ZEXT, 16, INT, WH, SSE2, 2, "punpckhbw", V128, PLAIN},
    {ANVIL_OP_ZEXT, 32, INT, WH, SSE2, 2, "punpckhwd", V128, PLAIN},
    {ANVIL_OP_ZEXT, 64, INT, WH, SSE2, 2, "punpckhdq", V128, PLAIN},
    /* Truncation: each wide lane's low half extended in place by shifting
     * it up and back (zero-extended bytes, sign-extended words), which the
     * saturating pack keeps; or the even dwords picked by shufps. */
    {ANVIL_OP_TRUNC, 8, INT, N, SSE2, 5, "packuswb", V128, PLAIN},
    {ANVIL_OP_TRUNC, 16, INT, N, SSE2, 5, "packssdw", V128, PLAIN},
    {ANVIL_OP_TRUNC, 32, INT, N, SSE2, 1, "shufps", V128, PLAIN},
};

const size_t x86_sse_isa_count = sizeof(x86_sse_isa) / sizeof(x86_sse_isa[0]);

bool x86_sse_two_address(const anvil_mir_func_t *mir)
{
    return !x86_sse_vex(anvil_mir_func_cpu_features(mir));
}

void x86_sse_legal_widths(struct anvil_mir_legal_target *target, const anvil_mir_func_t *mir)
{
    uint8_t widths = mir ? anvil_vector_isa_load_widths(x86_sse_isa, x86_sse_isa_count, anvil_mir_func_cpu_features(mir)) : 0;
    target->widths[ANVIL_MIR_REG_FPR] |= widths;
    target->fp_vector_widths |= widths;
}
