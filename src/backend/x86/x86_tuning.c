/* Performance facts of x86 CPU models (x86_tuning.h). */
#include "x86_tuning.h"
#include "anvil/anvil_internal.h"

#include <stdint.h>

/* A model that prefers narrower vectors than its features provide; a model
 * without an entry takes the widest.  Widths as clang 23 and GCC 16 choose
 * them where they agree, otherwise with the reason.  Intel's AVX-512 cores
 * lower their clock under sustained 512-bit work, so both compilers stay at
 * 256 bits there (for x86-64-v4 clang does, GCC takes 512); Zen 4 and Zen 5
 * run 512-bit operations at full clock.  Bulldozer, Piledriver and Zen 1
 * split 256-bit operations into two 128-bit halves: GCC stays at 128 bits
 * (clang takes 256).  Sandy Bridge and Ivy Bridge need no entry: AVX has
 * 256-bit FP rows and no 256-bit integer ones. */
static const struct {
    anvil_cpu_model_t model;
    uint16_t vector_bytes;
} x86_tuning_table[] = {
    {ANVIL_CPU_X86_64_BULLDOZER, 16},
    {ANVIL_CPU_X86_64_PILEDRIVER, 16},
    {ANVIL_CPU_X86_64_ZEN, 16},
    {ANVIL_CPU_X86_64_V4, 32},
    {ANVIL_CPU_X86_64_SKYLAKE_AVX512, 32},
    {ANVIL_CPU_X86_64_CASCADELAKE, 32},
    {ANVIL_CPU_X86_64_COOPERLAKE, 32},
    {ANVIL_CPU_X86_64_ICELAKE, 32},
    {ANVIL_CPU_X86_64_ICELAKE_SERVER, 32},
    {ANVIL_CPU_X86_64_TIGERLAKE, 32},
    {ANVIL_CPU_X86_64_ROCKETLAKE, 32},
    {ANVIL_CPU_X86_64_SAPPHIRERAPIDS, 32},
    {ANVIL_CPU_X86_64_EMERALDRAPIDS, 32},
    {ANVIL_CPU_X86_64_GRANITERAPIDS, 32},
    {ANVIL_CPU_X86_64_DIAMONDRAPIDS, 32},
};

size_t x86_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element)
{
    size_t widest = be->ops->widest_vector_bytes ? be->ops->widest_vector_bytes(be, element) : 0;
    anvil_cpu_model_t model = anvil_ctx_get_cpu(be->ctx);
    for (size_t entry = 0; entry < sizeof(x86_tuning_table) / sizeof(x86_tuning_table[0]); entry++) {
        if (x86_tuning_table[entry].model == model && x86_tuning_table[entry].vector_bytes < widest)
            return x86_tuning_table[entry].vector_bytes;
    }
    return widest;
}
