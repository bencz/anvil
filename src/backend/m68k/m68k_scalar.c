/* m68k scalar operations the IR prices on single values, as data: the cost
 * hook, MIR legality and the printer all read this table.  The m68k family
 * has no vector unit. */
#include "m68k_internal.h"

#define S ANVIL_VECTOR_SHAPE_SCALAR
#define FP ANVIL_VECTOR_LANES_FP
#define INT ANVIL_VECTOR_LANES_INT

const anvil_vector_isa_t m68k_scalar_isa[] = {
    /* fsqrt on every FPU (fssqrt/fdsqrt where the instructions round). */
    {ANVIL_OP_FSQRT, 0, FP, S, ANVIL_FEATURE_M68K_FPU, 4, "sqrt", 0, ANVIL_VECTOR_FORM_PLAIN},
    /* High half of a product: mulu.l/muls.l <ea>,Dh:Dl (the 68060 and
     * ColdFire keep only the low word). */
    {ANVIL_OP_UMULH, 32, INT, S, ANVIL_FEATURE_M68K_MUL64, 2, "mulu.l", 0, ANVIL_VECTOR_FORM_PLAIN},
    {ANVIL_OP_SMULH, 32, INT, S, ANVIL_FEATURE_M68K_MUL64, 2, "muls.l", 0, ANVIL_VECTOR_FORM_PLAIN},
};

const size_t m68k_scalar_isa_count = sizeof(m68k_scalar_isa) / sizeof(m68k_scalar_isa[0]);

unsigned anvil_m68k_operation_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    if (shape != ANVIL_VECTOR_SHAPE_SCALAR)
        return 0;
    return anvil_vector_isa_cost(m68k_scalar_isa, m68k_scalar_isa_count, be->ctx, operation, type, shape);
}
