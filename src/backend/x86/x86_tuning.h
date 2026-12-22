/* Performance facts of x86 CPU models, common to the i386 and x86-64
 * backends.  They are not instruction sets (those are the CPU features):
 * they say which of the available forms pays on the model. */
#ifndef ANVIL_X86_TUNING_H
#define ANVIL_X86_TUNING_H

#include "anvil/anvil.h"

#include <stdbool.h>

/* The widest vectors worth using for integer (`floating` false) or
 * floating-point lanes on `model` with `features`: what the model's tuning
 * prefers, never wider than the features provide (0: no vectors). */
unsigned anvil_x86_preferred_vector_bits(anvil_cpu_model_t model, anvil_cpu_features_t features, bool floating);

/* Whether PDEP/PEXT run in microcode on `model` (tens to hundreds of
 * cycles, depending on the mask), so a shift-and-mask sequence is faster. */
bool anvil_x86_slow_pdep_pext(anvil_cpu_model_t model);

#endif
