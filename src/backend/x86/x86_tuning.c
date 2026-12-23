/* Performance facts of x86 CPU models (x86_tuning.h). */
#include "x86_tuning.h"
#include "anvil/anvil_internal.h"

#include <stdint.h>

#define ARITHMETIC X86_LCP_ARITHMETIC
#define MOVES (X86_LCP_ARITHMETIC | X86_LCP_MOVE)

enum { X86_SLOW_MASKED_STORE_COST = 12 };

/* A model's facts; a model without an entry takes the widest vectors,
 * stalls on no prefix and runs masked stores at the vector table's price.
 *
 * Vector widths (vector_bytes, 0: the widest): as clang 23 and GCC 16
 * choose them where they agree, otherwise with the reason.  Intel's AVX-512
 * cores lower their clock under sustained 512-bit work, so both compilers
 * stay at 256 bits there (for x86-64-v4 clang does, GCC takes 512); Zen 4
 * and Zen 5 run 512-bit operations at full clock.  Bulldozer, Piledriver
 * and Zen 1 split 256-bit operations into two 128-bit halves: GCC stays at
 * 128 bits (clang takes 256).  Sandy Bridge and Ivy Bridge need no entry:
 * AVX has 256-bit FP rows and no 256-bit integer ones.
 *
 * Length-changing prefixes (lcp), from Agner Fog, "The microarchitecture
 * of Intel, AMD and VIA CPUs" (2026-05-23): the Pentium Pro, II and III
 * decoders take a few clocks more for an operand-size prefix with a 16-bit
 * immediate, `add bx, 200` and `mov word [mem], 9` but not `add bx, 9`
 * (6.3); the Core 2 and Nehalem predecoders take 6 clock cycles to recover,
 * paid once by a loop the loop buffer holds (8.2; Westmere is Nehalem's
 * shrink); Sandy Bridge to Skylake and its derivatives (Skylake-X, Cascade
 * Lake, Cooper Lake) keep 2 to 3 cycles for arithmetic and logic and none
 * for moves (9.2, 10.2, 11.2); Ice Lake and Tiger Lake take 3 cycles for
 * moves too (12.2; Rocket Lake's Cypress Cove is Ice Lake's Sunny Cove
 * core in another process).  The guide finds none on the Pentium 4, the
 * Atom, Silvermont, Goldmont and Knights Landing cores or any AMD core, and
 * does not measure Alder Lake and later Intel cores (0 there).
 * The x86-64 levels take the Intel cores' union, as GCC's generic tuning
 * avoids such moves (X86_TUNE_LCP_STALL, m_GENERIC).
 *
 * Masked vector stores (slow_masked_store): vmaskmovps/pd is microcoded on
 * the AMD cores, about 42 micro-operations and one store per 12 cycles at
 * 256 bits on Zen 3 and Zen 4 (llvm-mca's models; AMD documents the same
 * class of cost for the earlier cores), against 3 on Haswell and Skylake. */
static const struct {
    anvil_cpu_model_t model;
    uint16_t vector_bytes;
    uint8_t lcp;
    bool slow_masked_store;
} x86_tuning_table[] = {
    {ANVIL_CPU_X86_64_BULLDOZER, 16, 0, true},
    {ANVIL_CPU_X86_64_PILEDRIVER, 16, 0, true},
    {ANVIL_CPU_X86_64_ZEN, 16, 0, true},
    {ANVIL_CPU_X86_64_ZEN2, 0, 0, true},
    {ANVIL_CPU_X86_64_ZEN3, 0, 0, true},
    {ANVIL_CPU_X86_64_ZEN4, 0, 0, true},
    {ANVIL_CPU_X86_64_ZEN5, 0, 0, true},
    {ANVIL_CPU_X86_64_GENERIC, 0, MOVES, false},
    {ANVIL_CPU_X86_64_V2, 0, MOVES, false},
    {ANVIL_CPU_X86_64_V3, 0, MOVES, false},
    {ANVIL_CPU_X86_64_V4, 32, MOVES, false},
    {ANVIL_CPU_X86_PENTIUM_PRO, 0, MOVES, false},
    {ANVIL_CPU_X86_PENTIUM2, 0, MOVES, false},
    {ANVIL_CPU_X86_PENTIUM3, 0, MOVES, false},
    {ANVIL_CPU_X86_64_CORE2, 0, MOVES, false},
    {ANVIL_CPU_X86_64_NEHALEM, 0, MOVES, false},
    {ANVIL_CPU_X86_64_WESTMERE, 0, MOVES, false},
    {ANVIL_CPU_X86_64_SANDYBRIDGE, 0, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_IVYBRIDGE, 0, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_HASWELL, 0, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_BROADWELL, 0, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_SKYLAKE, 0, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_SKYLAKE_AVX512, 32, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_CASCADELAKE, 32, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_COOPERLAKE, 32, ARITHMETIC, false},
    {ANVIL_CPU_X86_64_ICELAKE, 32, MOVES, false},
    {ANVIL_CPU_X86_64_ICELAKE_SERVER, 32, MOVES, false},
    {ANVIL_CPU_X86_64_TIGERLAKE, 32, MOVES, false},
    {ANVIL_CPU_X86_64_ROCKETLAKE, 32, MOVES, false},
    {ANVIL_CPU_X86_64_SAPPHIRERAPIDS, 32, 0, false},
    {ANVIL_CPU_X86_64_EMERALDRAPIDS, 32, 0, false},
    {ANVIL_CPU_X86_64_GRANITERAPIDS, 32, 0, false},
    {ANVIL_CPU_X86_64_DIAMONDRAPIDS, 32, 0, false},
};

static size_t x86_tuning_entry(anvil_cpu_model_t model)
{
    for (size_t entry = 0; entry < sizeof(x86_tuning_table) / sizeof(x86_tuning_table[0]); entry++) {
        if (x86_tuning_table[entry].model == model)
            return entry;
    }
    return SIZE_MAX;
}

unsigned x86_tuned_vector_cost(anvil_backend_t *be, anvil_op_t operation, unsigned cost)
{
    if (!cost || operation != ANVIL_OP_MASKED_STORE)
        return cost;
    size_t entry = x86_tuning_entry(anvil_ctx_get_cpu(be->ctx));
    return entry != SIZE_MAX && x86_tuning_table[entry].slow_masked_store ? X86_SLOW_MASKED_STORE_COST : cost;
}

size_t x86_preferred_vector_bytes(anvil_backend_t *be, anvil_type_t *element)
{
    size_t widest = be->ops->widest_vector_bytes ? be->ops->widest_vector_bytes(be, element) : 0;
    size_t entry = x86_tuning_entry(anvil_ctx_get_cpu(be->ctx));
    if (entry != SIZE_MAX && x86_tuning_table[entry].vector_bytes && x86_tuning_table[entry].vector_bytes < widest)
        return x86_tuning_table[entry].vector_bytes;
    return widest;
}

unsigned x86_tuning_length_changing_prefixes(anvil_cpu_model_t model)
{
    size_t entry = x86_tuning_entry(model);
    return entry != SIZE_MAX ? x86_tuning_table[entry].lcp : 0;
}

bool x86_tuning_compare_stalls(anvil_backend_t *be, int64_t value, unsigned bits)
{
    return x86_tuning_immediate_stalls(x86_tuning_length_changing_prefixes(anvil_ctx_get_cpu(be->ctx)), bits / 8, value, false);
}

bool x86_tuning_immediate_stalls(unsigned lcp, unsigned bytes, int64_t value, bool move)
{
    if (bytes != 2)
        return false;
    if (move)
        return (lcp & X86_LCP_MOVE) != 0;
    return (lcp & X86_LCP_ARITHMETIC) && ((int16_t)value < INT8_MIN || (int16_t)value > INT8_MAX);
}
