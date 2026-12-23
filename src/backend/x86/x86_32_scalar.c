/* i386 scalar operations the IR prices on single values, as data: the cost
 * hook, MIR legality and the printer all read this table.  The FP unit is
 * SSE2 when the CPU has it and x87 otherwise, so SSE2 rows come first and
 * the x87 rows (any width) serve every other CPU.  Lane-wise operations
 * come from the x86 SSE table (x86_sse_isa.c), shared with x86-64. */
#include "x86_32_internal.h"
#include "asm/x86_sse_vector.h"
#include "x86_tuning.h"

#define SSE2 ANVIL_FEATURE_X86_SSE2
#define CMOV ANVIL_FEATURE_X86_CMOV
#define S ANVIL_VECTOR_SHAPE_SCALAR
#define LD ANVIL_VECTOR_SHAPE_LOAD
#define ST ANVIL_VECTOR_SHAPE_STORE
#define PLAIN ANVIL_VECTOR_FORM_PLAIN
#define FP ANVIL_VECTOR_LANES_FP
#define INT ANVIL_VECTOR_LANES_INT

const anvil_vector_isa_t x86_scalar_isa[] = {
    {ANVIL_OP_FSQRT, 32, FP, S, SSE2, 4, "sqrtss", 0, PLAIN},
    {ANVIL_OP_FSQRT, 64, FP, S, SSE2, 4, "sqrtsd", 0, PLAIN},
    {ANVIL_OP_FSQRT, 0, FP, S, 0, 4, "fsqrt", 0, PLAIN},
    /* FMA3 in XMM registers, as x86-64 prints it (its prerequisites include
     * SSE2: without it i386 keeps floating-point values on the x87 stack). */
    X86_FMA3_SCALAR_ROWS,
    /* High half of a product: one-operand mull/imull into edx:eax. */
    {ANVIL_OP_UMULH, 32, INT, S, 0, 3, "mull", 0, PLAIN},
    {ANVIL_OP_SMULH, 32, INT, S, 0, 3, "imull", 0, PLAIN},
    {ANVIL_OP_ROTL, 32, INT, S, 0, 1, "roll", 0, PLAIN},
    /* Bit counts and byte swaps as on x86-64 (x86_sse_isa.c), words only:
     * bsr and bsf take zero's count by a cmov, or a branch before the P6;
     * bswap came with the i486. */
    {ANVIL_OP_CTPOP, 32, INT, S, ANVIL_FEATURE_X86_POPCNT, 1, "popcntl", 0, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, S, ANVIL_FEATURE_X86_LZCNT, 1, "lzcntl", 0, PLAIN},
    {ANVIL_OP_CTLZ, 32, INT, S, 0, 4, "bsrl", 0, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, S, ANVIL_FEATURE_X86_BMI1, 1, "tzcntl", 0, PLAIN},
    {ANVIL_OP_CTTZ, 32, INT, S, 0, 3, "bsfl", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, S, ANVIL_FEATURE_X86_I486, 1, "bswapl", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, LD, ANVIL_FEATURE_X86_MOVBE, 1, "movbel", 0, PLAIN},
    {ANVIL_OP_BSWAP, 32, INT, ST, ANVIL_FEATURE_X86_MOVBE, 1, "movbel", 0, PLAIN},
    /* |x| (x86_gas_emit_abs): mov, neg, cmovs on P6 and later, otherwise
     * (x ^ s) - s with s the sign spread. */
    {ANVIL_OP_ABS, 32, INT, S, CMOV, 3, "cmovsl", 0, PLAIN},
    {ANVIL_OP_ABS, 32, INT, S, 0, 4, "sarl", 0, PLAIN},
};

const size_t x86_scalar_isa_count = sizeof(x86_scalar_isa) / sizeof(x86_scalar_isa[0]);

/* Lane operations whose scalar side (a broadcast source, a reduction
 * result) would be a 64-bit integer: a register pair here.  A shift count
 * is not: a count in a pair counts by its low word (the shared lowering). */
static bool needs_wide_scalar(anvil_op_t operation, anvil_type_t *type)
{
    anvil_type_t *lane = anvil_type_vector_element(type);
    return lane && anvil_type_is_integer(lane) && anvil_type_bit_width(lane) > 32 && (operation == ANVIL_OP_SPLAT || anvil_op_is_reduction(operation));
}

/* Vectors live in the XMM registers of the SSE2 FP unit: without SSE2 the
 * FPR class is x87 storage. */
bool x86_has_vectors(anvil_cpu_features_t features)
{
    return (features & ANVIL_FEATURE_X86_SSE2) != 0;
}

unsigned x86_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    if (anvil_vector_shape_is_scalar(shape))
        return anvil_vector_isa_cost(x86_scalar_isa, x86_scalar_isa_count, be->ctx, operation, type, shape);
    if (!x86_has_vectors(anvil_ctx_get_cpu_features(be->ctx)) || needs_wide_scalar(operation, type))
        return 0;
    return x86_tuned_vector_cost(be, operation, anvil_vector_isa_cost(x86_sse_isa, x86_sse_isa_count, be->ctx, operation, type, shape));
}

size_t x86_widest_vector_bytes(anvil_backend_t *be, anvil_type_t *element)
{
    return x86_has_vectors(anvil_ctx_get_cpu_features(be->ctx)) ? anvil_vector_isa_widest_bytes(x86_sse_isa, x86_sse_isa_count, be->ctx, element) : 0;
}
