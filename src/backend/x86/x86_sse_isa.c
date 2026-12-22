/* x86 128-bit vector instructions (SSE through SSE4.2, FMA3) as data: the
 * i386 and x86-64 cost hooks, MIR legality and the shared printer
 * (asm/x86_sse_vector.c) all read this table.  The scalar rows on general
 * registers (rotates, MULH, bit counts, byte swaps) are x86-64's; i386
 * prices its scalar operations in x86_32_scalar.c. */
#include "asm/x86_sse_vector.h"

#define SSE ANVIL_FEATURE_X86_SSE
#define SSE2 ANVIL_FEATURE_X86_SSE2
#define SSSE3 ANVIL_FEATURE_X86_SSSE3
#define SSE41 ANVIL_FEATURE_X86_SSE41
#define SSE42 ANVIL_FEATURE_X86_SSE42
#define FMA3 (ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_AVX)
#define POPCNT ANVIL_FEATURE_X86_POPCNT
#define LZCNT ANVIL_FEATURE_X86_LZCNT
#define BMI1 ANVIL_FEATURE_X86_BMI1
#define MOVBE ANVIL_FEATURE_X86_MOVBE
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE
#define L ANVIL_VECTOR_SHAPE_LANES
#define U ANVIL_VECTOR_SHAPE_UNIFORM
#define W2 ANVIL_VECTOR_SHAPE_WIDEN2
#define W4 ANVIL_VECTOR_SHAPE_WIDEN4
#define W8 ANVIL_VECTOR_SHAPE_WIDEN8
#define INT ANVIL_VECTOR_LANES_INT
#define FP ANVIL_VECTOR_LANES_FP
#define ANY ANVIL_VECTOR_LANES_ANY
#define V128 ANVIL_MIR_WIDTH(128)

const anvil_vector_isa_t x86_sse_isa[] = {
    {ANVIL_OP_LOAD, 0, ANY, L, SSE2, 1, "movups", V128},
    {ANVIL_OP_STORE, 0, ANY, L, SSE2, 1, "movups", V128},

    {ANVIL_OP_FADD, 32, FP, L, SSE, 1, "addps", V128},
    {ANVIL_OP_FADD, 64, FP, L, SSE2, 1, "addpd", V128},
    {ANVIL_OP_FSUB, 32, FP, L, SSE, 1, "subps", V128},
    {ANVIL_OP_FSUB, 64, FP, L, SSE2, 1, "subpd", V128},
    {ANVIL_OP_FMUL, 32, FP, L, SSE, 1, "mulps", V128},
    {ANVIL_OP_FMUL, 64, FP, L, SSE2, 1, "mulpd", V128},
    {ANVIL_OP_FDIV, 32, FP, L, SSE, 4, "divps", V128},
    {ANVIL_OP_FDIV, 64, FP, L, SSE2, 4, "divpd", V128},
    /* dst = a * b + dst (VEX encoded; the printer puts c in dst). */
    {ANVIL_OP_FMA, 32, FP, L, FMA3, 1, "vfmadd231ps", V128},
    {ANVIL_OP_FMA, 64, FP, L, FMA3, 1, "vfmadd231pd", V128},
    {ANVIL_OP_FMA, 32, FP, S, FMA3, 1, "vfmadd231ss", 0},
    {ANVIL_OP_FMA, 64, FP, S, FMA3, 1, "vfmadd231sd", 0},
    /* Square roots cost about a divide. */
    {ANVIL_OP_FSQRT, 32, FP, L, SSE, 4, "sqrtps", V128},
    {ANVIL_OP_FSQRT, 64, FP, L, SSE2, 4, "sqrtpd", V128},
    {ANVIL_OP_FSQRT, 32, FP, S, SSE, 4, "sqrtss", 0},
    {ANVIL_OP_FSQRT, 64, FP, S, SSE2, 4, "sqrtsd", 0},
    /* Rotates: by an immediate, or by CL (an emitter temporary). */
    {ANVIL_OP_ROTL, 32, INT, S, 0, 1, "roll", 0},
    {ANVIL_OP_ROTL, 64, INT, S, 0, 1, "rolq", 0},
    /* High half of a product: one-operand mul/imul into rdx:rax. */
    {ANVIL_OP_UMULH, 32, INT, S, 0, 3, "mull", 0},
    {ANVIL_OP_UMULH, 64, INT, S, 0, 3, "mulq", 0},
    {ANVIL_OP_SMULH, 32, INT, S, 0, 3, "imull", 0},
    {ANVIL_OP_SMULH, 64, INT, S, 0, 3, "imulq", 0},
    /* Bit counts: popcnt, lzcnt and tzcnt where the CPU has them, else bsr
     * and bsf with zero's count moved in by cmov from a printer temporary
     * (x86_gas_emit_bit_operation).  Byte swaps in a register or, with
     * movbe, folded into a load or a store. */
    {ANVIL_OP_CTPOP, 32, INT, S, POPCNT, 1, "popcntl", 0},
    {ANVIL_OP_CTPOP, 64, INT, S, POPCNT, 1, "popcntq", 0},
    {ANVIL_OP_CTLZ, 32, INT, S, LZCNT, 1, "lzcntl", 0},
    {ANVIL_OP_CTLZ, 64, INT, S, LZCNT, 1, "lzcntq", 0},
    {ANVIL_OP_CTLZ, 32, INT, S, 0, 4, "bsrl", 0},
    {ANVIL_OP_CTLZ, 64, INT, S, 0, 4, "bsrq", 0},
    {ANVIL_OP_CTTZ, 32, INT, S, BMI1, 1, "tzcntl", 0},
    {ANVIL_OP_CTTZ, 64, INT, S, BMI1, 1, "tzcntq", 0},
    {ANVIL_OP_CTTZ, 32, INT, S, 0, 3, "bsfl", 0},
    {ANVIL_OP_CTTZ, 64, INT, S, 0, 3, "bsfq", 0},
    {ANVIL_OP_BSWAP, 32, INT, S, 0, 1, "bswapl", 0},
    {ANVIL_OP_BSWAP, 64, INT, S, 0, 1, "bswapq", 0},
    {ANVIL_OP_BSWAP, 32, INT, LD, MOVBE, 1, "movbel", 0},
    {ANVIL_OP_BSWAP, 64, INT, LD, MOVBE, 1, "movbeq", 0},
    {ANVIL_OP_BSWAP, 32, INT, ST, MOVBE, 1, "movbel", 0},
    {ANVIL_OP_BSWAP, 64, INT, ST, MOVBE, 1, "movbeq", 0},

    /* Broadcasts; the printer expands the integer ones from a GPR. */
    {ANVIL_OP_SPLAT, 32, FP, L, SSE, 1, "shufps", V128},
    {ANVIL_OP_SPLAT, 64, FP, L, SSE2, 1, "unpcklpd", V128},
    {ANVIL_OP_SPLAT, 8, INT, L, SSE2, 3, "punpcklbw", V128},
    {ANVIL_OP_SPLAT, 16, INT, L, SSE2, 2, "pshuflw", V128},
    {ANVIL_OP_SPLAT, 32, INT, L, SSE2, 2, "pshufd", V128},
    {ANVIL_OP_SPLAT, 64, INT, L, SSE2, 2, "punpcklqdq", V128},

    {ANVIL_OP_ADD, 8, INT, L, SSE2, 1, "paddb", V128},
    {ANVIL_OP_ADD, 16, INT, L, SSE2, 1, "paddw", V128},
    {ANVIL_OP_ADD, 32, INT, L, SSE2, 1, "paddd", V128},
    {ANVIL_OP_ADD, 64, INT, L, SSE2, 1, "paddq", V128},
    {ANVIL_OP_SUB, 8, INT, L, SSE2, 1, "psubb", V128},
    {ANVIL_OP_SUB, 16, INT, L, SSE2, 1, "psubw", V128},
    {ANVIL_OP_SUB, 32, INT, L, SSE2, 1, "psubd", V128},
    {ANVIL_OP_SUB, 64, INT, L, SSE2, 1, "psubq", V128},
    {ANVIL_OP_MUL, 16, INT, L, SSE2, 1, "pmullw", V128},
    {ANVIL_OP_MUL, 32, INT, L, SSE41, 2, "pmulld", V128},
    /* Saturating byte and word arithmetic. */
    {ANVIL_OP_ADD_SAT_U, 8, INT, L, SSE2, 1, "paddusb", V128},
    {ANVIL_OP_ADD_SAT_U, 16, INT, L, SSE2, 1, "paddusw", V128},
    {ANVIL_OP_ADD_SAT_S, 8, INT, L, SSE2, 1, "paddsb", V128},
    {ANVIL_OP_ADD_SAT_S, 16, INT, L, SSE2, 1, "paddsw", V128},
    {ANVIL_OP_SUB_SAT_U, 8, INT, L, SSE2, 1, "psubusb", V128},
    {ANVIL_OP_SUB_SAT_U, 16, INT, L, SSE2, 1, "psubusw", V128},
    {ANVIL_OP_SUB_SAT_S, 8, INT, L, SSE2, 1, "psubsb", V128},
    {ANVIL_OP_SUB_SAT_S, 16, INT, L, SSE2, 1, "psubsw", V128},
    {ANVIL_OP_AND, 0, INT, L, SSE2, 1, "pand", V128},
    {ANVIL_OP_OR, 0, INT, L, SSE2, 1, "por", V128},
    {ANVIL_OP_XOR, 0, INT, L, SSE2, 1, "pxor", V128},

    /* SSE shifts take one count for every lane (no byte shifts, no 64-bit
     * arithmetic shift before AVX-512). */
    {ANVIL_OP_SHL, 16, INT, U, SSE2, 1, "psllw", V128},
    {ANVIL_OP_SHL, 32, INT, U, SSE2, 1, "pslld", V128},
    {ANVIL_OP_SHL, 64, INT, U, SSE2, 1, "psllq", V128},
    {ANVIL_OP_SHR, 16, INT, U, SSE2, 1, "psrlw", V128},
    {ANVIL_OP_SHR, 32, INT, U, SSE2, 1, "psrld", V128},
    {ANVIL_OP_SHR, 64, INT, U, SSE2, 1, "psrlq", V128},
    {ANVIL_OP_SAR, 16, INT, U, SSE2, 1, "psraw", V128},
    {ANVIL_OP_SAR, 32, INT, U, SSE2, 1, "psrad", V128},

    /* Lane compares produce all-ones / zero masks.  The printer swaps
     * operands for < and <=, and complements (pxor with all ones) for !=,
     * >= and <=.  Unsigned order compares a lane with the unsigned max/min
     * of both: a <=u b is max(a, b) == b. */
    {ANVIL_OP_CMP_EQ, 8, INT, L, SSE2, 1, "pcmpeqb", V128},
    {ANVIL_OP_CMP_EQ, 16, INT, L, SSE2, 1, "pcmpeqw", V128},
    {ANVIL_OP_CMP_EQ, 32, INT, L, SSE2, 1, "pcmpeqd", V128},
    {ANVIL_OP_CMP_EQ, 64, INT, L, SSE41, 1, "pcmpeqq", V128},
    {ANVIL_OP_CMP_NE, 8, INT, L, SSE2, 2, "pcmpeqb", V128},
    {ANVIL_OP_CMP_NE, 16, INT, L, SSE2, 2, "pcmpeqw", V128},
    {ANVIL_OP_CMP_NE, 32, INT, L, SSE2, 2, "pcmpeqd", V128},
    {ANVIL_OP_CMP_NE, 64, INT, L, SSE41, 2, "pcmpeqq", V128},
    {ANVIL_OP_CMP_GT, 8, INT, L, SSE2, 1, "pcmpgtb", V128},
    {ANVIL_OP_CMP_GT, 16, INT, L, SSE2, 1, "pcmpgtw", V128},
    {ANVIL_OP_CMP_GT, 32, INT, L, SSE2, 1, "pcmpgtd", V128},
    {ANVIL_OP_CMP_GT, 64, INT, L, SSE42, 1, "pcmpgtq", V128},
    {ANVIL_OP_CMP_LT, 8, INT, L, SSE2, 1, "pcmpgtb", V128},
    {ANVIL_OP_CMP_LT, 16, INT, L, SSE2, 1, "pcmpgtw", V128},
    {ANVIL_OP_CMP_LT, 32, INT, L, SSE2, 1, "pcmpgtd", V128},
    {ANVIL_OP_CMP_LT, 64, INT, L, SSE42, 1, "pcmpgtq", V128},
    {ANVIL_OP_CMP_GE, 8, INT, L, SSE2, 2, "pcmpgtb", V128},
    {ANVIL_OP_CMP_GE, 16, INT, L, SSE2, 2, "pcmpgtw", V128},
    {ANVIL_OP_CMP_GE, 32, INT, L, SSE2, 2, "pcmpgtd", V128},
    {ANVIL_OP_CMP_GE, 64, INT, L, SSE42, 2, "pcmpgtq", V128},
    {ANVIL_OP_CMP_LE, 8, INT, L, SSE2, 2, "pcmpgtb", V128},
    {ANVIL_OP_CMP_LE, 16, INT, L, SSE2, 2, "pcmpgtw", V128},
    {ANVIL_OP_CMP_LE, 32, INT, L, SSE2, 2, "pcmpgtd", V128},
    {ANVIL_OP_CMP_LE, 64, INT, L, SSE42, 2, "pcmpgtq", V128},
    {ANVIL_OP_CMP_ULE, 8, INT, L, SSE2, 2, "pmaxub", V128},
    {ANVIL_OP_CMP_ULE, 16, INT, L, SSE41, 2, "pmaxuw", V128},
    {ANVIL_OP_CMP_ULE, 32, INT, L, SSE41, 2, "pmaxud", V128},
    {ANVIL_OP_CMP_UGE, 8, INT, L, SSE2, 2, "pminub", V128},
    {ANVIL_OP_CMP_UGE, 16, INT, L, SSE41, 2, "pminuw", V128},
    {ANVIL_OP_CMP_UGE, 32, INT, L, SSE41, 2, "pminud", V128},
    {ANVIL_OP_CMP_UGT, 8, INT, L, SSE2, 3, "pmaxub", V128},
    {ANVIL_OP_CMP_UGT, 16, INT, L, SSE41, 3, "pmaxuw", V128},
    {ANVIL_OP_CMP_UGT, 32, INT, L, SSE41, 3, "pmaxud", V128},
    {ANVIL_OP_CMP_ULT, 8, INT, L, SSE2, 3, "pminub", V128},
    {ANVIL_OP_CMP_ULT, 16, INT, L, SSE41, 3, "pminuw", V128},
    {ANVIL_OP_CMP_ULT, 32, INT, L, SSE41, 3, "pminud", V128},
    /* Every predicate: one cmpps/cmppd, or two for one/ueq. */
    {ANVIL_OP_FCMP, 32, FP, L, SSE, 2, "cmpps", V128},
    {ANVIL_OP_FCMP, 64, FP, L, SSE2, 2, "cmppd", V128},

    /* (mask & then) | (~mask & else). */
    {ANVIL_OP_SELECT, 0, ANY, L, SSE2, 3, "pand", V128},

    /* Reductions fold halves (64, 32, 16, 8 bits) with the lane operation
     * named here.  REDUCE_OR's cost is that of a lane mask
     * (pmovmskb), the form every vectorized exit test uses. */
    {ANVIL_OP_REDUCE_OR, 0, INT, L, SSE2, 2, "por", V128},
    {ANVIL_OP_REDUCE_ADD, 8, INT, L, SSE2, 6, "paddb", V128},
    {ANVIL_OP_REDUCE_ADD, 16, INT, L, SSE2, 5, "paddw", V128},
    {ANVIL_OP_REDUCE_ADD, 32, INT, L, SSE2, 4, "paddd", V128},
    {ANVIL_OP_REDUCE_ADD, 64, INT, L, SSE2, 3, "paddq", V128},
    {ANVIL_OP_REDUCE_AND, 8, INT, L, SSE2, 6, "pand", V128},
    {ANVIL_OP_REDUCE_AND, 16, INT, L, SSE2, 5, "pand", V128},
    {ANVIL_OP_REDUCE_AND, 32, INT, L, SSE2, 4, "pand", V128},
    {ANVIL_OP_REDUCE_AND, 64, INT, L, SSE2, 3, "pand", V128},
    {ANVIL_OP_REDUCE_XOR, 8, INT, L, SSE2, 6, "pxor", V128},
    {ANVIL_OP_REDUCE_XOR, 16, INT, L, SSE2, 5, "pxor", V128},
    {ANVIL_OP_REDUCE_XOR, 32, INT, L, SSE2, 4, "pxor", V128},
    {ANVIL_OP_REDUCE_XOR, 64, INT, L, SSE2, 3, "pxor", V128},
    {ANVIL_OP_REDUCE_SMAX, 8, INT, L, SSE41, 6, "pmaxsb", V128},
    {ANVIL_OP_REDUCE_SMAX, 16, INT, L, SSE2, 5, "pmaxsw", V128},
    {ANVIL_OP_REDUCE_SMAX, 32, INT, L, SSE41, 4, "pmaxsd", V128},
    {ANVIL_OP_REDUCE_SMIN, 8, INT, L, SSE41, 6, "pminsb", V128},
    {ANVIL_OP_REDUCE_SMIN, 16, INT, L, SSE2, 5, "pminsw", V128},
    {ANVIL_OP_REDUCE_SMIN, 32, INT, L, SSE41, 4, "pminsd", V128},
    {ANVIL_OP_REDUCE_UMAX, 8, INT, L, SSE2, 6, "pmaxub", V128},
    {ANVIL_OP_REDUCE_UMAX, 16, INT, L, SSE41, 5, "pmaxuw", V128},
    {ANVIL_OP_REDUCE_UMAX, 32, INT, L, SSE41, 4, "pmaxud", V128},
    {ANVIL_OP_REDUCE_UMIN, 8, INT, L, SSE2, 6, "pminub", V128},
    {ANVIL_OP_REDUCE_UMIN, 16, INT, L, SSE41, 5, "pminuw", V128},
    {ANVIL_OP_REDUCE_UMIN, 32, INT, L, SSE41, 4, "pminud", V128},
    {ANVIL_OP_REDUCE_FADD, 32, FP, L, SSE, 4, "addps", V128},
    {ANVIL_OP_REDUCE_FADD, 64, FP, L, SSE2, 3, "addpd", V128},

    /* Narrow lanes summed into wider accumulator lanes (lane width is the
     * accumulator's).  The printer forms the partial sums in a temporary,
     * then adds them: bytes through psadbw against zero (each half's sum in
     * its low dword), signed words through pmaddwd by ones, unsigned words
     * as the two halves of each dword, signed bytes through pmaddubsw by
     * ones and pmaddwd. */
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W4, SSE2, 2, "psadbw", V128},
    {ANVIL_OP_ACCUM_ZEXT, 64, INT, W8, SSE2, 2, "psadbw", V128},
    {ANVIL_OP_ACCUM_ZEXT, 32, INT, W2, SSE2, 5, "psrld", V128},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W2, SSE2, 3, "pmaddwd", V128},
    {ANVIL_OP_ACCUM_SEXT, 32, INT, W4, SSSE3, 5, "pmaddubsw", V128},
};

const size_t x86_sse_isa_count = sizeof(x86_sse_isa) / sizeof(x86_sse_isa[0]);
