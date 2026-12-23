/* Performance facts of x86 CPU models, common to the i386 and x86-64
 * backends.  They are not instruction sets (those are the CPU features and
 * the vector table's rows): they say which of the available forms pays on
 * the model. */
#ifndef ANVIL_X86_TUNING_H
#define ANVIL_X86_TUNING_H

#include "anvil/anvil.h"

#include <stddef.h>

/* The preferred_vector_bytes hook of both x86 backends: the backend's
 * widest_vector_bytes for the lane type, narrowed to what the context's CPU
 * model prefers. */
size_t x86_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element);

#endif
