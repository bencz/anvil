/* Performance facts of x86 CPU models, common to the i386 and x86-64
 * backends.  They are not instruction sets (those are the CPU features and
 * the vector table's rows): they say which of the available forms pays on
 * the model. */
#ifndef ANVIL_X86_TUNING_H
#define ANVIL_X86_TUNING_H

#include "anvil/anvil.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The preferred_vector_bytes hook of both x86 backends: the backend's
 * widest_vector_bytes for the lane type, narrowed to what the context's CPU
 * model prefers. */
size_t x86_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element);

/* The instructions whose operand-size prefix changes their length (a
 * 16-bit immediate where the unprefixed form takes 32 bits) and stalls the
 * model's instruction-length decoder: arithmetic, logic and compares with
 * an immediate outside imm8's range, and moves of any 16-bit immediate. */
enum {
    X86_LCP_ARITHMETIC = 1u << 0,
    X86_LCP_MOVE = 1u << 1,
};

/* The X86_LCP_* forms the model stalls on (0: none). */
unsigned x86_tuning_length_changing_prefixes(anvil_cpu_model_t model);

/* Whether the immediate `value` of a `bytes`-wide instruction (`move`: a
 * mov, else an arithmetic, logic or compare one) stalls a model with the
 * X86_LCP_* forms `lcp`: a 16-bit immediate, which arithmetic avoids
 * within imm8's range. */
bool x86_tuning_immediate_stalls(unsigned lcp, unsigned bytes, int64_t value, bool move);

/* Whether a `bits`-wide compare with `value` stalls the decoder of the
 * backend context's CPU model: the printer then reads the constant from a
 * register (the compare_immediate hooks, x86_address.h). */
bool x86_tuning_compare_stalls(anvil_backend_t *be, int64_t value, unsigned bits);

/* The vector_operation_cost of both x86 backends for a priced form: the
 * table's `cost`, raised on the models where that form runs slower than
 * the table assumes. */
unsigned x86_tuned_vector_cost(anvil_backend_t *be, anvil_op_t operation, unsigned cost);

#endif
