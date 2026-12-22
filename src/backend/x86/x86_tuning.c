/* Performance facts of x86 CPU models (x86_tuning.h). */
#include "x86_tuning.h"

#include <stddef.h>
#include <stdint.h>

/* A model whose preferences differ from what its features allow; a model
 * without an entry prefers the widest vectors its features provide, with
 * integer lanes at 128 bits under AVX without AVX2 (AVX has no 256-bit
 * integer instructions). */
typedef struct {
    anvil_cpu_model_t model;
    uint16_t int_vector_bits;
    uint16_t fp_vector_bits;
    bool slow_pdep_pext;
} x86_tuning_t;

/* Widths as clang 23 and GCC 16 choose them, where they agree; otherwise
 * the reason is given.  Intel's AVX-512 cores lower their clock under
 * sustained 512-bit work, so both compilers stay at 256 bits there (for
 * x86-64-v4 clang does, GCC takes 512); Zen 4 and Zen 5 run 512-bit
 * operations at full clock. */
static const x86_tuning_t x86_tuning_table[] = {
    /* Bulldozer and Zen 1 split 256-bit operations into two 128-bit
     * halves: GCC stays at 128 bits (clang takes 256). */
    { ANVIL_CPU_X86_64_BULLDOZER, 128, 128, false },
    { ANVIL_CPU_X86_64_ZEN, 128, 128, true },
    { ANVIL_CPU_X86_64_ZEN2, 0, 0, true },
    { ANVIL_CPU_X86_64_V4, 256, 256, false },
    { ANVIL_CPU_X86_64_SKYLAKE_AVX512, 256, 256, false },
    { ANVIL_CPU_X86_64_CASCADELAKE, 256, 256, false },
    { ANVIL_CPU_X86_64_COOPERLAKE, 256, 256, false },
    { ANVIL_CPU_X86_64_ICELAKE, 256, 256, false },
    { ANVIL_CPU_X86_64_ICELAKE_SERVER, 256, 256, false },
    { ANVIL_CPU_X86_64_TIGERLAKE, 256, 256, false },
    { ANVIL_CPU_X86_64_ROCKETLAKE, 256, 256, false },
    { ANVIL_CPU_X86_64_SAPPHIRERAPIDS, 256, 256, false },
    { ANVIL_CPU_X86_64_EMERALDRAPIDS, 256, 256, false },
    { ANVIL_CPU_X86_64_GRANITERAPIDS, 256, 256, false },
    { ANVIL_CPU_X86_64_DIAMONDRAPIDS, 256, 256, false },
};

static const x86_tuning_t *x86_tuning(anvil_cpu_model_t model)
{
    for (size_t i = 0; i < sizeof x86_tuning_table / sizeof x86_tuning_table[0]; i++) {
        if (x86_tuning_table[i].model == model)
            return &x86_tuning_table[i];
    }
    return NULL;
}

static unsigned x86_feature_vector_bits(anvil_cpu_features_t features, bool floating)
{
    if (features & ANVIL_FEATURE_X86_AVX512F)
        return 512;
    if (features & ANVIL_FEATURE_X86_AVX2)
        return 256;
    if (features & ANVIL_FEATURE_X86_AVX)
        return floating ? 256 : 128;
    if (features & ANVIL_FEATURE_X86_SSE2)
        return 128;
    return floating && (features & ANVIL_FEATURE_X86_SSE) ? 128 : 0;
}

unsigned anvil_x86_preferred_vector_bits(anvil_cpu_model_t model, anvil_cpu_features_t features, bool floating)
{
    unsigned bits = x86_feature_vector_bits(features, floating);
    const x86_tuning_t *tuning = x86_tuning(model);
    unsigned preferred = tuning ? (floating ? tuning->fp_vector_bits : tuning->int_vector_bits) : 0;
    return preferred && preferred < bits ? preferred : bits;
}

bool anvil_x86_slow_pdep_pext(anvil_cpu_model_t model)
{
    const x86_tuning_t *tuning = x86_tuning(model);
    return tuning && tuning->slow_pdep_pext;
}
