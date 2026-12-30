/*
 * ANVIL - CPU model catalogue
 *
 * Contains the CPU model feature table, accessors for CPU model names /
 * features / default CPU-per-architecture, and the private
 * anvil_update_cpu_features() helper used by context.c when the model or
 * feature overrides change.
 *
 * Extracted from context.c to keep that file focused on the lifecycle of
 * an anvil_ctx_t itself.
 */

#include <string.h>
#include "anvil/anvil_internal.h"
#include <stddef.h>

/* ============================================================================
 * CPU Model Information Tables
 * ============================================================================ */

/* CPU model name table */
typedef struct {
    anvil_cpu_model_t model;
    const char *name;
    anvil_arch_t arch;
    anvil_cpu_features_t features;
    const anvil_sched_model_t *sched;  /* NULL: never scheduled */
    anvil_cpu_loop_costs_t loop;
} cpu_model_info_t;

/* Scheduling models (anvil_sched_model_t).  Latencies in cycles; a unit
 * that is not pipelined stays busy `busy` cycles.  Sources: the vendors'
 * optimization manuals and timing tables (Intel, AMD, the Arm Software
 * Optimization Guides, IBM's POWER and z/Architecture processor guides,
 * the Freescale and IBM PowerPC core manuals, Motorola's 68000-family and
 * ColdFire manuals), checked against LLVM's scheduling models where it has
 * them; coarse, as a scheduler needs. */
#define SCHED_MODEL(id, label, width, ordered, integer_units, memory_units, fp_units, branch_units, alu, mul, mul_busy, div, div_busy, load, fadd, fmul, \
                    fdiv, fdiv_busy, vector)                                                                                                         \
    static const anvil_sched_model_t id = {                                                                                                         \
        .name = label,                                                                                                                              \
        .issue_width = width,                                                                                                                       \
        .in_order = ordered,                                                                                                                        \
        .units = {[ANVIL_SCHED_UNIT_INTEGER] = integer_units, [ANVIL_SCHED_UNIT_MEMORY] = memory_units, [ANVIL_SCHED_UNIT_FP_VECTOR] = fp_units,    \
                  [ANVIL_SCHED_UNIT_BRANCH] = branch_units},                                                                                        \
        .timing = {[ANVIL_SCHED_ALU] = {alu, 1}, [ANVIL_SCHED_MUL] = {mul, mul_busy}, [ANVIL_SCHED_DIV] = {div, div_busy},                         \
                   [ANVIL_SCHED_LOAD] = {load, 1}, [ANVIL_SCHED_STORE] = {1, 1}, [ANVIL_SCHED_FP_ADD] = {fadd, 1},                                \
                   [ANVIL_SCHED_FP_MUL] = {fmul, 1}, [ANVIL_SCHED_FP_DIV] = {fdiv, fdiv_busy}, [ANVIL_SCHED_VECTOR] = {vector, 1},                \
                   [ANVIL_SCHED_BRANCH] = {1, 1}},                                                                                                  \
    }
#define IN_ORDER true
#define OUT_OF_ORDER false

/*          id                 name            width order        int mem fp br  alu mul busy div busy load fadd fmul fdiv busy vector
 *
 * x86: the 386 and 486 run one instruction at a time (their multiplier and
 * divider hold the pipeline), the Pentium pairs two in its U and V pipes;
 * from the Pentium Pro on, out of order. */
SCHED_MODEL(sched_i386,        "i386",          1, IN_ORDER,     1, 1, 1, 1,  1, 12, 12, 38, 38, 1, 20, 25, 88, 88, 1);
SCHED_MODEL(sched_i486,        "i486",          1, IN_ORDER,     1, 1, 1, 1,  1, 13, 13, 40, 40, 1, 10, 16, 73, 73, 1);
SCHED_MODEL(sched_p5,          "pentium",       2, IN_ORDER,     2, 2, 1, 1,  1, 10, 10, 41, 41, 1, 3, 3, 39, 39, 1);
SCHED_MODEL(sched_p6,          "pentium-pro",   3, OUT_OF_ORDER, 2, 2, 1, 1,  1, 4, 1, 39, 39, 3, 3, 5, 38, 38, 2);
SCHED_MODEL(sched_netburst,    "pentium4",      3, OUT_OF_ORDER, 3, 2, 2, 1,  1, 14, 3, 70, 30, 4, 5, 7, 38, 38, 2);
SCHED_MODEL(sched_k6,          "k6",            2, OUT_OF_ORDER, 2, 2, 1, 1,  1, 3, 1, 20, 20, 2, 2, 2, 21, 21, 2);
SCHED_MODEL(sched_k7,          "athlon",        3, OUT_OF_ORDER, 3, 2, 3, 1,  1, 4, 1, 40, 40, 3, 4, 4, 20, 17, 2);
SCHED_MODEL(sched_k8,          "k8",            3, OUT_OF_ORDER, 3, 2, 3, 1,  1, 3, 1, 40, 40, 3, 4, 4, 20, 17, 2);
SCHED_MODEL(sched_core2,       "core2",         4, OUT_OF_ORDER, 3, 2, 3, 1,  1, 3, 1, 40, 22, 3, 3, 5, 32, 31, 1);
SCHED_MODEL(sched_nehalem,     "nehalem",       4, OUT_OF_ORDER, 3, 2, 3, 1,  1, 3, 1, 40, 26, 4, 3, 5, 22, 22, 1);
SCHED_MODEL(sched_sandybridge, "sandybridge",   4, OUT_OF_ORDER, 3, 3, 3, 1,  1, 3, 1, 40, 25, 5, 3, 5, 22, 22, 1);
SCHED_MODEL(sched_haswell,     "haswell",       4, OUT_OF_ORDER, 4, 3, 3, 2,  1, 3, 1, 40, 24, 5, 3, 5, 20, 14, 1);
SCHED_MODEL(sched_skylake,     "skylake",       4, OUT_OF_ORDER, 4, 3, 3, 2,  1, 3, 1, 42, 24, 5, 4, 4, 14, 4, 1);
SCHED_MODEL(sched_icelake,     "icelake",       5, OUT_OF_ORDER, 4, 4, 3, 2,  1, 3, 1, 18, 6, 5, 4, 4, 14, 4, 1);
SCHED_MODEL(sched_goldencove,  "alderlake",     6, OUT_OF_ORDER, 5, 5, 3, 2,  1, 3, 1, 15, 8, 5, 3, 4, 13, 4, 1);
SCHED_MODEL(sched_crestmont,   "sierraforest",  6, OUT_OF_ORDER, 4, 3, 3, 2,  1, 3, 1, 20, 10, 4, 3, 4, 14, 7, 1);
SCHED_MODEL(sched_bulldozer,   "bulldozer",     4, OUT_OF_ORDER, 2, 2, 2, 1,  1, 4, 2, 40, 40, 4, 5, 5, 27, 20, 2);
SCHED_MODEL(sched_zen,         "zen",           5, OUT_OF_ORDER, 4, 2, 4, 2,  1, 3, 1, 30, 14, 4, 3, 3, 13, 4, 1);
SCHED_MODEL(sched_zen3,        "zen3",          6, OUT_OF_ORDER, 4, 3, 4, 2,  1, 3, 1, 18, 7, 4, 3, 3, 13, 5, 1);
SCHED_MODEL(sched_zen5,        "zen5",          8, OUT_OF_ORDER, 6, 4, 4, 2,  1, 3, 1, 14, 7, 4, 2, 3, 13, 5, 1);
/* ARM64: the Cortex-A53, A55, A510 and A520 issue in order; the others
 * rename and run out of order. */
SCHED_MODEL(sched_cortex_a53,  "cortex-a53",    2, IN_ORDER,     2, 1, 2, 1,  1, 3, 1, 12, 12, 3, 4, 4, 18, 18, 3);
SCHED_MODEL(sched_cortex_a55,  "cortex-a55",    2, IN_ORDER,     2, 2, 2, 1,  1, 3, 1, 12, 12, 3, 4, 4, 22, 22, 3);
SCHED_MODEL(sched_cortex_a510, "cortex-a510",   3, IN_ORDER,     3, 2, 2, 1,  1, 3, 1, 12, 12, 3, 4, 4, 22, 22, 3);
SCHED_MODEL(sched_cortex_a57,  "cortex-a57",    3, OUT_OF_ORDER, 2, 2, 2, 1,  1, 3, 1, 12, 12, 4, 5, 5, 17, 17, 3);
SCHED_MODEL(sched_cortex_a72,  "cortex-a72",    3, OUT_OF_ORDER, 2, 2, 2, 1,  1, 3, 1, 12, 12, 4, 3, 3, 11, 11, 3);
SCHED_MODEL(sched_cortex_a73,  "cortex-a73",    2, OUT_OF_ORDER, 2, 2, 2, 1,  1, 3, 1, 12, 12, 4, 3, 3, 11, 11, 3);
SCHED_MODEL(sched_cortex_a76,  "cortex-a76",    4, OUT_OF_ORDER, 3, 2, 2, 1,  1, 2, 1, 12, 12, 4, 2, 3, 10, 7, 2);
SCHED_MODEL(sched_cortex_x1,   "cortex-x1",     5, OUT_OF_ORDER, 4, 3, 4, 2,  1, 2, 1, 12, 12, 4, 2, 3, 10, 7, 2);
SCHED_MODEL(sched_cortex_a710, "cortex-a710",   5, OUT_OF_ORDER, 4, 3, 2, 2,  1, 2, 1, 12, 12, 4, 2, 3, 10, 7, 2);
SCHED_MODEL(sched_cortex_x2,   "cortex-x2",     6, OUT_OF_ORDER, 6, 3, 4, 2,  1, 2, 1, 12, 12, 4, 2, 3, 10, 5, 2);
SCHED_MODEL(sched_apple_m1,    "apple-m1",      8, OUT_OF_ORDER, 6, 3, 4, 2,  1, 3, 1, 9, 9, 4, 3, 4, 10, 5, 2);
SCHED_MODEL(sched_ampere1,     "ampere1",       4, OUT_OF_ORDER, 4, 3, 2, 1,  1, 3, 1, 18, 18, 4, 3, 4, 12, 12, 2);
SCHED_MODEL(sched_oryon,       "oryon-1",       8, OUT_OF_ORDER, 6, 4, 4, 2,  1, 3, 1, 9, 9, 4, 2, 3, 10, 5, 2);
/* PowerPC: the 601, 603, 750 (G3), 7400 (G4) and 440 dispatch in order to
 * units holding one instruction each, POWER6 issues in order; the 604,
 * 7450, e500mc, e5500, 476 and the POWER4 line run out of order.  Integer
 * results take two cycles from POWER4 to POWER10. */
SCHED_MODEL(sched_ppc601,      "601",           3, IN_ORDER,     1, 1, 1, 1,  1, 5, 5, 36, 36, 2, 4, 5, 31, 31, 1);
SCHED_MODEL(sched_ppc603,      "603",           2, IN_ORDER,     1, 1, 1, 1,  1, 5, 2, 37, 37, 2, 3, 4, 33, 33, 1);
SCHED_MODEL(sched_ppc604,      "604",           4, OUT_OF_ORDER, 3, 1, 1, 1,  1, 4, 2, 20, 20, 2, 3, 3, 32, 32, 1);
SCHED_MODEL(sched_ppc750,      "g3",            2, IN_ORDER,     2, 1, 1, 1,  1, 4, 2, 19, 19, 2, 3, 4, 31, 31, 1);
SCHED_MODEL(sched_ppc7400,     "g4",            2, IN_ORDER,     2, 1, 1, 1,  1, 4, 2, 19, 19, 2, 3, 4, 31, 31, 2);
SCHED_MODEL(sched_ppc7450,     "g4e",           3, OUT_OF_ORDER, 4, 1, 1, 1,  1, 4, 2, 23, 23, 3, 5, 5, 35, 35, 2);
SCHED_MODEL(sched_ppc440,      "440fp",         2, IN_ORDER,     2, 1, 1, 1,  1, 4, 1, 33, 33, 3, 5, 5, 33, 33, 1);
SCHED_MODEL(sched_ppc476,      "476fp",         5, OUT_OF_ORDER, 2, 1, 1, 1,  1, 4, 1, 21, 21, 4, 6, 6, 32, 32, 1);
SCHED_MODEL(sched_e500mc,      "e500mc",        2, OUT_OF_ORDER, 2, 1, 1, 1,  1, 4, 1, 15, 15, 3, 6, 6, 32, 32, 1);
SCHED_MODEL(sched_e5500,       "e5500",         2, OUT_OF_ORDER, 2, 1, 1, 1,  1, 4, 1, 15, 15, 3, 7, 7, 32, 32, 2);
SCHED_MODEL(sched_power4,      "power4",        5, OUT_OF_ORDER, 2, 2, 2, 1,  2, 6, 2, 36, 33, 4, 6, 6, 33, 28, 2);
SCHED_MODEL(sched_power6,      "power6",        4, IN_ORDER,     2, 2, 2, 1,  1, 6, 1, 40, 40, 4, 6, 6, 32, 32, 3);
SCHED_MODEL(sched_power7,      "power7",        6, OUT_OF_ORDER, 2, 2, 4, 1,  2, 4, 1, 36, 36, 3, 6, 6, 33, 26, 2);
SCHED_MODEL(sched_power8,      "power8",        8, OUT_OF_ORDER, 2, 4, 4, 2,  2, 4, 1, 23, 23, 3, 6, 6, 33, 29, 2);
SCHED_MODEL(sched_power9,      "power9",        6, OUT_OF_ORDER, 4, 4, 4, 1,  2, 5, 1, 26, 26, 4, 7, 7, 33, 27, 2);
SCHED_MODEL(sched_power10,     "power10",       8, OUT_OF_ORDER, 4, 4, 4, 2,  2, 4, 1, 19, 19, 4, 5, 5, 24, 18, 2);
/* IBM mainframes: in order up to the z10 (one instruction a cycle before
 * the z990's two pipes), out of order from the z196. */
SCHED_MODEL(sched_s390_g1,     "g1",            1, IN_ORDER,     1, 1, 1, 1,  1, 8, 8, 40, 40, 2, 4, 5, 30, 30, 1);
SCHED_MODEL(sched_s390_g5,     "g5",            1, IN_ORDER,     1, 1, 1, 1,  1, 6, 2, 40, 40, 2, 4, 5, 30, 30, 1);
SCHED_MODEL(sched_z900,        "z900",          1, IN_ORDER,     1, 1, 1, 1,  1, 6, 2, 40, 40, 3, 6, 6, 30, 30, 1);
SCHED_MODEL(sched_z990,        "z990",          2, IN_ORDER,     2, 2, 1, 1,  1, 6, 2, 40, 40, 3, 6, 6, 30, 30, 1);
SCHED_MODEL(sched_z10,         "z10",           2, IN_ORDER,     2, 2, 1, 1,  1, 8, 2, 40, 40, 4, 8, 8, 30, 30, 1);
SCHED_MODEL(sched_z196,        "z196",          3, OUT_OF_ORDER, 2, 2, 1, 1,  1, 6, 1, 30, 30, 4, 8, 8, 30, 30, 3);
SCHED_MODEL(sched_z13,         "z13",           6, OUT_OF_ORDER, 4, 2, 2, 2,  1, 6, 1, 20, 20, 4, 7, 7, 30, 30, 3);
/* Motorola 68000 family and ColdFire, in order, in cycles of the shortest
 * register operation: the 68000 to 68030 and CPU32 run one microcoded
 * instruction at a time (a memory operand, a multiply or a divide holds
 * the core; the 68881 beside the 68020 and 68030 works by coprocessor
 * protocol); the 68040 pipelines its integer unit and its FPU; the 68060
 * issues two integer instructions a cycle; ColdFire V2 and V4e pipeline
 * one a cycle, V4e with an FPU.  Motorola's user's manuals and ColdFire
 * core references; LLVM has no m68k scheduling model to check against. */
SCHED_MODEL(sched_m68000,      "68000",         1, IN_ORDER,     1, 1, 1, 1,  1, 17, 17, 35, 35, 2, 20, 20, 40, 40, 1);
SCHED_MODEL(sched_m68020,      "68020",         1, IN_ORDER,     1, 1, 1, 1,  1, 14, 14, 30, 30, 2, 12, 16, 25, 25, 1);
SCHED_MODEL(sched_m68040,      "68040",         1, IN_ORDER,     1, 1, 1, 1,  1, 12, 12, 22, 22, 2, 3, 5, 38, 38, 1);
SCHED_MODEL(sched_m68060,      "68060",         2, IN_ORDER,     2, 1, 1, 1,  1, 2, 2, 22, 22, 2, 3, 3, 37, 37, 1);
SCHED_MODEL(sched_cfv2,        "cfv2",          1, IN_ORDER,     1, 1, 1, 1,  1, 3, 3, 35, 35, 2, 20, 20, 40, 40, 1);
SCHED_MODEL(sched_cfv4e,       "cfv4e",         1, IN_ORDER,     1, 1, 1, 1,  1, 2, 2, 35, 35, 2, 4, 4, 23, 23, 1);

#undef IN_ORDER
#undef OUT_OF_ORDER
#undef SCHED_MODEL

#define X86_BASE (ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX | ANVIL_FEATURE_X86_CMOV | ANVIL_FEATURE_X86_SSE | ANVIL_FEATURE_X86_SSE2)
#define X86_V2 (X86_BASE | ANVIL_FEATURE_X86_CX16 | ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_SSSE3 | ANVIL_FEATURE_X86_SSE41 | ANVIL_FEATURE_X86_SSE42 | \
                ANVIL_FEATURE_X86_POPCNT)
#define X86_V3 (X86_V2 | ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_BMI1 | ANVIL_FEATURE_X86_BMI2 | ANVIL_FEATURE_X86_F16C | \
                ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_LZCNT | ANVIL_FEATURE_X86_MOVBE)
#define X86_AVX512_V4 (ANVIL_FEATURE_X86_AVX512F | ANVIL_FEATURE_X86_AVX512CD | ANVIL_FEATURE_X86_AVX512BW | ANVIL_FEATURE_X86_AVX512DQ | \
                       ANVIL_FEATURE_X86_AVX512VL)
#define X86_V4 (X86_V3 | X86_AVX512_V4)
#define X86_AVX512_ICELAKE (X86_AVX512_V4 | ANVIL_FEATURE_X86_AVX512VNNI | ANVIL_FEATURE_X86_AVX512VBMI | ANVIL_FEATURE_X86_AVX512VBMI2 | \
                            ANVIL_FEATURE_X86_AVX512BITALG | ANVIL_FEATURE_X86_AVX512VPOPCNTDQ | ANVIL_FEATURE_X86_AVX512IFMA)
#define X86_AVX512_SAPPHIRERAPIDS (X86_AVX512_ICELAKE | ANVIL_FEATURE_X86_AVX512BF16 | ANVIL_FEATURE_X86_AVX512FP16)
#define X86_GF_CRYPTO (ANVIL_FEATURE_X86_SHA | ANVIL_FEATURE_X86_VAES | ANVIL_FEATURE_X86_VPCLMULQDQ | ANVIL_FEATURE_X86_GFNI)
#define X86_HASWELL (X86_V3 | ANVIL_FEATURE_X86_PCLMUL)
#define X86_SKYLAKE (X86_HASWELL | ANVIL_FEATURE_X86_ADX | ANVIL_FEATURE_X86_AES)
#define X86_SKYLAKE_AVX512 (X86_SKYLAKE | X86_AVX512_V4)
#define X86_ICELAKE (X86_SKYLAKE | X86_AVX512_ICELAKE | X86_GF_CRYPTO)
#define X86_SAPPHIRERAPIDS (X86_SKYLAKE | X86_AVX512_SAPPHIRERAPIDS | X86_GF_CRYPTO | ANVIL_FEATURE_X86_AVXVNNI)
#define X86_ALDERLAKE (X86_SKYLAKE | X86_GF_CRYPTO | ANVIL_FEATURE_X86_AVXVNNI)
#define X86_ARROWLAKE (X86_ALDERLAKE | ANVIL_FEATURE_X86_AVXIFMA | ANVIL_FEATURE_X86_AVXVNNIINT8 | ANVIL_FEATURE_X86_CMPCCXADD)
#define X86_BULLDOZER (X86_BASE | ANVIL_FEATURE_X86_CX16 | ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_SSSE3 | ANVIL_FEATURE_X86_SSE41 | \
                       ANVIL_FEATURE_X86_SSE42 | ANVIL_FEATURE_X86_SSE4A | ANVIL_FEATURE_X86_POPCNT | ANVIL_FEATURE_X86_LZCNT | ANVIL_FEATURE_X86_AVX | \
                       ANVIL_FEATURE_X86_AES | ANVIL_FEATURE_X86_PCLMUL)
#define X86_ZEN (X86_SKYLAKE | ANVIL_FEATURE_X86_SHA | ANVIL_FEATURE_X86_SSE4A)
#define X86_ZEN3 (X86_ZEN | ANVIL_FEATURE_X86_VAES | ANVIL_FEATURE_X86_VPCLMULQDQ)
/* Zen 4 has the Sapphire Rapids AVX-512 set but FP16. */
#define X86_ZEN4 (X86_ZEN3 | ANVIL_FEATURE_X86_GFNI | X86_AVX512_ICELAKE | ANVIL_FEATURE_X86_AVX512BF16)

/* Each machine adds to its predecessor's facilities. */
#define ZARCH_ESA390 (ANVIL_FEATURE_ZARCH_IMMREL | ANVIL_FEATURE_ZARCH_STRING | ANVIL_FEATURE_ZARCH_CMPMVE)
#define ZARCH_G5 (ZARCH_ESA390 | ANVIL_FEATURE_ZARCH_HFP_EXT | ANVIL_FEATURE_ZARCH_BFP)
/* z/Architecture: the G5's instructions and 64-bit registers. */
#define ZARCH_Z900 (ZARCH_G5 | ANVIL_FEATURE_ZARCH_64BIT)
#define ZARCH_Z990 (ZARCH_Z900 | ANVIL_FEATURE_ZARCH_LONGDISP | ANVIL_FEATURE_ZARCH_HFPM)
#define ZARCH_Z9 (ZARCH_Z990 | ANVIL_FEATURE_ZARCH_EIMM | ANVIL_FEATURE_ZARCH_DFP | ANVIL_FEATURE_ZARCH_FPR_GR)
#define ZARCH_Z10 (ZARCH_Z9 | ANVIL_FEATURE_ZARCH_GIE | ANVIL_FEATURE_ZARCH_EXECUTE_EXT)
#define ZARCH_Z196 (ZARCH_Z10 | ANVIL_FEATURE_ZARCH_HIGHWORD | ANVIL_FEATURE_ZARCH_INTERLOCKED | ANVIL_FEATURE_ZARCH_DISTINCT | ANVIL_FEATURE_ZARCH_FAST_SERIAL | \
                    ANVIL_FEATURE_ZARCH_LOADSTORE | ANVIL_FEATURE_ZARCH_POPCOUNT | ANVIL_FEATURE_ZARCH_FPEXT)
#define ZARCH_ZEC12 (ZARCH_Z196 | ANVIL_FEATURE_ZARCH_MISCEXT | ANVIL_FEATURE_ZARCH_INTERLOCKED2 | ANVIL_FEATURE_ZARCH_DFP_ZONED)
#define ZARCH_Z13 (ZARCH_ZEC12 | ANVIL_FEATURE_ZARCH_VECTOR | ANVIL_FEATURE_ZARCH_LOADSTORE2 | ANVIL_FEATURE_ZARCH_DFP_PACKED | ANVIL_FEATURE_ZARCH_LZRB)
#define ZARCH_Z14 (ZARCH_Z13 | ANVIL_FEATURE_ZARCH_MISCEXT2 | ANVIL_FEATURE_ZARCH_VECTOR_ENH1 | ANVIL_FEATURE_ZARCH_VECTOR_PD)
#define ZARCH_Z15 (ZARCH_Z14 | ANVIL_FEATURE_ZARCH_MISCEXT3 | ANVIL_FEATURE_ZARCH_VECTOR_ENH2 | ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH)
#define ZARCH_Z16 (ZARCH_Z15 | ANVIL_FEATURE_ZARCH_NNPA | ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH2)

/* The graphics group (fsel, fres, frsqrte, stfiwx) and the time base. */
#define PPC_CLASSIC (ANVIL_FEATURE_PPC_GFXOPT | ANVIL_FEATURE_PPC_MFTB)
#define PPC_POWER4 (PPC_CLASSIC | ANVIL_FEATURE_PPC_64BIT | ANVIL_FEATURE_PPC_64BIT_MODE | ANVIL_FEATURE_PPC_FSQRT | ANVIL_FEATURE_PPC_MFOCRF)
#define PPC_POWER5 (PPC_POWER4 | ANVIL_FEATURE_PPC_POPCNTB)
#define PPC_POWER5X (PPC_POWER5 | ANVIL_FEATURE_PPC_FPRND)
#define PPC_POWER6 (PPC_POWER5X | ANVIL_FEATURE_PPC_ALTIVEC | ANVIL_FEATURE_PPC_CMPB | ANVIL_FEATURE_PPC_DFP | ANVIL_FEATURE_PPC_FCPSGN | ANVIL_FEATURE_PPC_LFIWAX)
#define PPC_POWER7 (PPC_POWER6 | ANVIL_FEATURE_PPC_FPCVT | ANVIL_FEATURE_PPC_VSX | ANVIL_FEATURE_PPC_POPCNTD | ANVIL_FEATURE_PPC_ISEL | ANVIL_FEATURE_PPC_LDBRX)
#define PPC_POWER8 (PPC_POWER7 | ANVIL_FEATURE_PPC_HTM | ANVIL_FEATURE_PPC_POWER8_VEC | ANVIL_FEATURE_PPC_DIRECT_MOVE | ANVIL_FEATURE_PPC_PARTWORD_ATOMICS | \
                    ANVIL_FEATURE_PPC_ISA207)
#define PPC_POWER9 (PPC_POWER8 | ANVIL_FEATURE_PPC_POWER9_VEC | ANVIL_FEATURE_PPC_ISA300)
/* POWER10 dropped transactional memory. */
#define PPC_POWER10 ((PPC_POWER9 & ~ANVIL_FEATURE_PPC_HTM) | ANVIL_FEATURE_PPC_MMA | ANVIL_FEATURE_PPC_PCREL | ANVIL_FEATURE_PPC_PREFIXED | \
                     ANVIL_FEATURE_PPC_POWER10_VEC | ANVIL_FEATURE_PPC_ISA310)

/* The 68020's integer set with a 68881/68882; ColdFire's ISA_A base. */
#define M68K_68020 (ANVIL_FEATURE_M68K_MUL32 | ANVIL_FEATURE_M68K_MUL64 | ANVIL_FEATURE_M68K_DIV32 | ANVIL_FEATURE_M68K_EXTB | ANVIL_FEATURE_M68K_FPU | \
                    ANVIL_FEATURE_M68K_CAS | ANVIL_FEATURE_M68K_UNALIGNED | ANVIL_FEATURE_M68K_SCALED_INDEX | ANVIL_FEATURE_M68K_SCALED_INDEX8 | \
                    ANVIL_FEATURE_M68K_BARREL_SHIFT)
#define M68K_COLDFIRE (ANVIL_FEATURE_M68K_MUL32 | ANVIL_FEATURE_M68K_EXTB | ANVIL_FEATURE_M68K_COLDFIRE | ANVIL_FEATURE_M68K_UNALIGNED | \
                       ANVIL_FEATURE_M68K_SCALED_INDEX | ANVIL_FEATURE_M68K_BARREL_SHIFT)

#define ARM64_V8_CRYPTO (ANVIL_FEATURE_ARM64_NEON | ANVIL_FEATURE_ARM64_CRC32 | ANVIL_FEATURE_ARM64_AES | ANVIL_FEATURE_ARM64_SHA1 | ANVIL_FEATURE_ARM64_SHA256)
#define ARM64_V8_2_CORE (ARM64_V8_CRYPTO | ANVIL_FEATURE_ARM64_ATOMICS | ANVIL_FEATURE_ARM64_RCPC | ANVIL_FEATURE_ARM64_FP16 | ANVIL_FEATURE_ARM64_DOTPROD | \
                         ANVIL_FEATURE_ARM64_RDM)
#define ARM64_V8_1 (ANVIL_FEATURE_ARM64_NEON | ANVIL_FEATURE_ARM64_CRC32 | ANVIL_FEATURE_ARM64_ATOMICS | ANVIL_FEATURE_ARM64_RDM)
#define ARM64_V8_3 (ARM64_V8_1 | ANVIL_FEATURE_ARM64_RCPC | ANVIL_FEATURE_ARM64_JSCVT | ANVIL_FEATURE_ARM64_FCMA | ANVIL_FEATURE_ARM64_PAUTH)
#define ARM64_V8_4 (ANVIL_FEATURE_ARM64_DOTPROD | ANVIL_FEATURE_ARM64_LSE2 | ANVIL_FEATURE_ARM64_RCPC2 | ANVIL_FEATURE_ARM64_FLAGM)
#define ARM64_V8_5 (ARM64_V8_3 | ARM64_V8_4 | ANVIL_FEATURE_ARM64_FRINTTS | ANVIL_FEATURE_ARM64_BTI)
#define ARM64_V8_6 (ARM64_V8_5 | ANVIL_FEATURE_ARM64_BF16 | ANVIL_FEATURE_ARM64_I8MM)
#define ARM64_V9 (ARM64_V8_5 | ANVIL_FEATURE_ARM64_FP16 | ANVIL_FEATURE_ARM64_SVE | ANVIL_FEATURE_ARM64_SVE2)
#define ARM64_V9_4 (ARM64_V9 | ARM64_V8_6 | ANVIL_FEATURE_ARM64_MOPS | ANVIL_FEATURE_ARM64_SVE2P1 | ANVIL_FEATURE_ARM64_CSSC)
/* The Armv9.0 cores' common set, without the optional cryptography. */
#define ARM64_V9_CORE (ARM64_V9 | ARM64_V8_6 | ANVIL_FEATURE_ARM64_FHM | ANVIL_FEATURE_ARM64_SVE_BITPERM)
#define ARM64_APPLE_M1 (ARM64_V8_2_CORE | ARM64_V8_4 | ANVIL_FEATURE_ARM64_JSCVT | ANVIL_FEATURE_ARM64_FCMA | ANVIL_FEATURE_ARM64_PAUTH | \
                        ANVIL_FEATURE_ARM64_FRINTTS | ANVIL_FEATURE_ARM64_FHM | ANVIL_FEATURE_ARM64_SHA3)
#define ARM64_APPLE_M2 (ARM64_APPLE_M1 | ANVIL_FEATURE_ARM64_BF16 | ANVIL_FEATURE_ARM64_I8MM | ANVIL_FEATURE_ARM64_BTI)

/* Loop costs (anvil_cpu_loop_costs_t): the loop buffer and the issue slots
 * a taken branch leaves empty, its bubble in cycles times the issue width.
 * A loop buffer or an issue width named "LLVM" is the LoopMicroOpBufferSize
 * or the IssueWidth of LLVM's scheduling model of that core (the Sched*.td
 * files under llvm/lib/Target/<target>).  "In-order: one cycle" is the
 * bubble of a core that fetches a taken branch's target only once the
 * branch has issued, where no manual gives a figure. */
#define LOOP_COSTS(buffer, slots) { .loop_buffer = (buffer), .taken_branch = (slots) }
/* No model: a narrow core, branches free. */
#define LOOP_UNKNOWN LOOP_COSTS(0, 0)
/* 80386, one instruction per cycle: Jcc takes 7 + m clocks taken, 3 not
 * (Intel386 Programmer's Reference Manual, instruction timings). */
#define LOOP_I386 LOOP_COSTS(0, 4)
/* i486: Jcc takes 3 clocks taken, 1 not (i486 Programmer's Reference). */
#define LOOP_I486 LOOP_COSTS(0, 2)
/* Pentium: a branch the BTB predicts pairs in the V pipe with no bubble
 * (Intel Pentium Processor Optimization Manual). */
#define LOOP_P5 LOOP_COSTS(0, 0)
/* P6: three decoders, a taken branch starts a new 16-byte fetch block one
 * cycle later (Agner Fog, The microarchitecture of Intel, AMD and VIA
 * CPUs: PPro, PII and PIII). */
#define LOOP_P6 LOOP_COSTS(0, 3)
/* K6: two decoders; no published bubble, the P6's cycle assumed. */
#define LOOP_K6 LOOP_COSTS(0, 2)
/* K7, K8, K10: three decoders, one taken branch per two clocks (Agner
 * Fog: AMD K8 and K10). */
#define LOOP_K8 LOOP_COSTS(0, 3)
/* NetBurst: the trace cache delivers its micro-ops along predicted taken
 * branches (Intel optimization manual). */
#define LOOP_NETBURST LOOP_COSTS(0, 0)
/* Core 2: an 18-instruction loop stream detector (Intel optimization
 * manual, Intel Core microarchitecture); Nehalem: 28 micro-ops. */
#define LOOP_CORE2 LOOP_COSTS(18, 0)
#define LOOP_NEHALEM LOOP_COSTS(28, 0)
/* Sandy Bridge, Haswell, Skylake to Ice Lake, Golden Cove: LLVM (28, 50,
 * 50, 72).  LLVM tunes generic x86-64 for the Sandy Bridge model too. */
#define LOOP_SANDY_BRIDGE LOOP_COSTS(28, 0)
#define LOOP_HASWELL LOOP_COSTS(50, 0)
#define LOOP_GOLDEN_COVE LOOP_COSTS(72, 0)
/* Crestmont and Darkmont: no loop buffer documented. */
#define LOOP_INTEL_ECORE LOOP_COSTS(0, 0)
/* Bulldozer: LLVM (no loop buffer, issue width 4); the K10's cycle. */
#define LOOP_BULLDOZER LOOP_COSTS(0, 4)
/* Zen: LLVM (Zen and Zen 2: no loop buffer; Zen 3: 96; Zen 4: 108). */
#define LOOP_ZEN LOOP_COSTS(0, 0)
#define LOOP_ZEN3 LOOP_COSTS(96, 0)
#define LOOP_ZEN4 LOOP_COSTS(108, 0)
/* Arm: LLVM (A53, A55: no loop buffer, issue width 2; A510: none, 3; A57,
 * N1, N2, V1, V2: 16; Ampere1: 32; Cyclone, which LLVM uses for the Apple
 * cores, and Oryon: none), the in-order cores' cycle.  The architecture
 * levels and generic code take the Cortex-A57 class. */
#define LOOP_ARM_INORDER2 LOOP_COSTS(0, 2)
#define LOOP_ARM_INORDER3 LOOP_COSTS(0, 3)
#define LOOP_CORTEX_A57 LOOP_COSTS(16, 0)
#define LOOP_AMPERE1 LOOP_COSTS(32, 0)
#define LOOP_ARM_NO_BUFFER LOOP_COSTS(0, 0)
/* PowerPC 750 and 7400 (and the 7450): the branch target instruction
 * cache feeds a predicted taken branch's target with no bubble (MPC750 and
 * MPC7410 user's manuals). */
#define LOOP_PPC_BTIC LOOP_COSTS(0, 0)
/* 601, 603, 604: three, two and four instructions per cycle (their user's
 * manuals), no target cache, in-order: one cycle. */
#define LOOP_PPC_601 LOOP_COSTS(0, 3)
#define LOOP_PPC_603 LOOP_COSTS(0, 2)
#define LOOP_PPC_604 LOOP_COSTS(0, 4)
/* Book E and e5500/e6500: LLVM (e500mc, e5500: issue width 2), in-order:
 * one cycle. */
#define LOOP_PPC_EMBEDDED LOOP_COSTS(0, 2)
/* 970 and the POWER4 and POWER5 it derives from: LLVM (G5: issue width 4),
 * one cycle (a taken branch ends the dispatch group).  POWER6 is in-order,
 * two per cycle and thread. */
#define LOOP_PPC_970 LOOP_COSTS(0, 4)
#define LOOP_PPC_POWER6 LOOP_COSTS(0, 2)
/* POWER7, POWER8 and later: LLVM (40; 60, POWER11 as POWER10).  A taken
 * branch ends the dispatch group of up to six or eight; no manual gives
 * the slots that costs.  Two keep the four copies of crc32's byte loop
 * that brought its instruction count to clang's (doc/REVIEW.md, P50). */
#define LOOP_PPC_POWER7 LOOP_COSTS(40, 2)
#define LOOP_PPC_POWER8 LOOP_COSTS(60, 2)
/* Mainframes: S/370 to z900 issue one instruction per cycle, z990 to z10
 * two, in order (one cycle); z196 and later run out of order (LLVM: Z196,
 * Z13 to Z17, no loop buffer). */
#define LOOP_MAINFRAME_SCALAR LOOP_COSTS(0, 1)
#define LOOP_MAINFRAME_INORDER LOOP_COSTS(0, 2)
#define LOOP_MAINFRAME_OOO LOOP_COSTS(0, 0)
/* m68k and ColdFire: in-order, one instruction issued per cycle at most
 * (two on the 68060), no loop buffer the policy can use (the 68010's loop
 * mode holds one one-word instruction and its DBcc); in-order: one cycle
 * on every model, the 68060's branch cache included, whose taken-branch
 * figure is not checked. */
#define LOOP_M68K LOOP_COSTS(0, 1)

static const cpu_model_info_t cpu_model_table[] = {
    /* Generic */
    { ANVIL_CPU_GENERIC, "generic", ANVIL_ARCH_COUNT, 0, NULL, LOOP_UNKNOWN },
    
    /* PowerPC 32-bit: GCC's rs6000-cpus.def and LLVM's PPC.td.  The 601
     * has no time base (its RTC registers) and no graphics group; the 603,
     * 604 and 750 have both, the 7400 and 7450 add AltiVec.  Book E cores
     * have a classic FPU (the e500v1/v2 SPE cores, which have none, are not
     * modeled). */
    { ANVIL_CPU_PPC_G3, "g3", ANVIL_ARCH_PPC32, PPC_CLASSIC, &sched_ppc750, LOOP_PPC_BTIC },
    { ANVIL_CPU_PPC_G4, "g4", ANVIL_ARCH_PPC32, PPC_CLASSIC | ANVIL_FEATURE_PPC_ALTIVEC, &sched_ppc7400, LOOP_PPC_BTIC },
    { ANVIL_CPU_PPC_G4E, "g4e", ANVIL_ARCH_PPC32, PPC_CLASSIC | ANVIL_FEATURE_PPC_ALTIVEC, &sched_ppc7450, LOOP_PPC_BTIC },
    { ANVIL_CPU_PPC_601, "601", ANVIL_ARCH_PPC32, 0, &sched_ppc601, LOOP_PPC_601 },
    { ANVIL_CPU_PPC_603, "603", ANVIL_ARCH_PPC32, PPC_CLASSIC, &sched_ppc603, LOOP_PPC_603 },
    { ANVIL_CPU_PPC_604, "604", ANVIL_ARCH_PPC32, PPC_CLASSIC, &sched_ppc604, LOOP_PPC_604 },
    { ANVIL_CPU_PPC_E500MC, "e500mc", ANVIL_ARCH_PPC32, PPC_CLASSIC | ANVIL_FEATURE_PPC_ISEL, &sched_e500mc, LOOP_PPC_EMBEDDED },
    /* No fsqrt, no isel. */
    { ANVIL_CPU_PPC_440FP, "440fp", ANVIL_ARCH_PPC32, ANVIL_FEATURE_PPC_MFTB, &sched_ppc440, LOOP_PPC_EMBEDDED },
    { ANVIL_CPU_PPC_476FP, "476fp", ANVIL_ARCH_PPC32,
        PPC_CLASSIC | ANVIL_FEATURE_PPC_MFOCRF | ANVIL_FEATURE_PPC_FPRND | ANVIL_FEATURE_PPC_CMPB | ANVIL_FEATURE_PPC_POPCNTB, &sched_ppc476, LOOP_PPC_EMBEDDED },

    /* PowerPC 64-bit */
    { ANVIL_CPU_PPC64_970, "970", ANVIL_ARCH_PPC64, PPC_POWER4 | ANVIL_FEATURE_PPC_ALTIVEC, &sched_power4, LOOP_PPC_970 },
    { ANVIL_CPU_PPC64_970FX, "970fx", ANVIL_ARCH_PPC64, PPC_POWER4 | ANVIL_FEATURE_PPC_ALTIVEC, &sched_power4, LOOP_PPC_970 },
    { ANVIL_CPU_PPC64_970MP, "970mp", ANVIL_ARCH_PPC64, PPC_POWER4 | ANVIL_FEATURE_PPC_ALTIVEC, &sched_power4, LOOP_PPC_970 },
    { ANVIL_CPU_PPC64_POWER4, "power4", ANVIL_ARCH_PPC64, PPC_POWER4, &sched_power4, LOOP_PPC_970 },
    { ANVIL_CPU_PPC64_POWER4P, "power4+", ANVIL_ARCH_PPC64, PPC_POWER4, &sched_power4, LOOP_PPC_970 },
    /* popcntb (ISA 2.02) from POWER5, popcntd (ISA 2.06) from POWER7. */
    { ANVIL_CPU_PPC64_POWER5, "power5", ANVIL_ARCH_PPC64, PPC_POWER5, &sched_power4, LOOP_PPC_970 },
    { ANVIL_CPU_PPC64_POWER5P, "power5+", ANVIL_ARCH_PPC64, PPC_POWER5X, &sched_power4, LOOP_PPC_970 },
    { ANVIL_CPU_PPC64_POWER6, "power6", ANVIL_ARCH_PPC64, PPC_POWER6, &sched_power6, LOOP_PPC_POWER6 },
    { ANVIL_CPU_PPC64_POWER7, "power7", ANVIL_ARCH_PPC64, PPC_POWER7, &sched_power7, LOOP_PPC_POWER7 },
    { ANVIL_CPU_PPC64_POWER8, "power8", ANVIL_ARCH_PPC64, PPC_POWER8, &sched_power8, LOOP_PPC_POWER8 },
    { ANVIL_CPU_PPC64_POWER9, "power9", ANVIL_ARCH_PPC64, PPC_POWER9, &sched_power9, LOOP_PPC_POWER8 },
    { ANVIL_CPU_PPC64_POWER10, "power10", ANVIL_ARCH_PPC64, PPC_POWER10, &sched_power10, LOOP_PPC_POWER8 },
    /* Nothing compiler-visible beyond POWER10 (GCC and LLVM agree). */
    { ANVIL_CPU_PPC64_POWER11, "power11", ANVIL_ARCH_PPC64, PPC_POWER10, &sched_power10, LOOP_PPC_POWER8 },
    { ANVIL_CPU_PPC64_E5500, "e5500", ANVIL_ARCH_PPC64,
        ANVIL_FEATURE_PPC_64BIT | ANVIL_FEATURE_PPC_64BIT_MODE | PPC_CLASSIC | ANVIL_FEATURE_PPC_ISEL | ANVIL_FEATURE_PPC_MFOCRF, &sched_e5500, LOOP_PPC_EMBEDDED },
    { ANVIL_CPU_PPC64_E6500, "e6500", ANVIL_ARCH_PPC64,
        ANVIL_FEATURE_PPC_64BIT | ANVIL_FEATURE_PPC_64BIT_MODE | PPC_CLASSIC | ANVIL_FEATURE_PPC_ISEL | ANVIL_FEATURE_PPC_MFOCRF |
            ANVIL_FEATURE_PPC_ALTIVEC, &sched_e5500, LOOP_PPC_EMBEDDED },

    /* IBM mainframes: the facilities the Principles of Operation
     * (SA22-7832) lists for each machine, checked against LLVM's
     * SystemZProcessors.td (llvm-mc -mcpu=X) where LLVM models them. */
    { ANVIL_CPU_S370_BASE, "s370", ANVIL_ARCH_S370, 0, &sched_s390_g1, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_S370_XA, "s370-xa", ANVIL_ARCH_S370_XA, 0, &sched_s390_g1, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_S390_G1, "g1", ANVIL_ARCH_S390, ZARCH_ESA390, &sched_s390_g1, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_S390_G2, "g2", ANVIL_ARCH_S390, ZARCH_ESA390, &sched_s390_g1, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_S390_G3, "g3", ANVIL_ARCH_S390, ZARCH_ESA390, &sched_s390_g1, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_S390_G4, "g4", ANVIL_ARCH_S390, ZARCH_ESA390, &sched_s390_g1, LOOP_MAINFRAME_SCALAR },
    /* G5 brought the BFP and HFP-extension facilities. */
    { ANVIL_CPU_S390_G5, "g5", ANVIL_ARCH_S390, ZARCH_G5, &sched_s390_g5, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_S390_G6, "g6", ANVIL_ARCH_S390, ZARCH_G5, &sched_s390_g5, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_ZARCH_Z900, "z900", ANVIL_ARCH_ZARCH, ZARCH_Z900, &sched_z900, LOOP_MAINFRAME_SCALAR },
    { ANVIL_CPU_ZARCH_Z990, "z990", ANVIL_ARCH_ZARCH, ZARCH_Z990, &sched_z990, LOOP_MAINFRAME_INORDER },
    { ANVIL_CPU_ZARCH_Z9, "z9", ANVIL_ARCH_ZARCH, ZARCH_Z9, &sched_z990, LOOP_MAINFRAME_INORDER },
    { ANVIL_CPU_ZARCH_Z10, "z10", ANVIL_ARCH_ZARCH, ZARCH_Z10, &sched_z10, LOOP_MAINFRAME_INORDER },
    { ANVIL_CPU_ZARCH_Z196, "z196", ANVIL_ARCH_ZARCH, ZARCH_Z196, &sched_z196, LOOP_MAINFRAME_OOO },
    { ANVIL_CPU_ZARCH_ZEC12, "zec12", ANVIL_ARCH_ZARCH, ZARCH_ZEC12, &sched_z196, LOOP_MAINFRAME_OOO },
    { ANVIL_CPU_ZARCH_Z13, "z13", ANVIL_ARCH_ZARCH, ZARCH_Z13, &sched_z13, LOOP_MAINFRAME_OOO },
    { ANVIL_CPU_ZARCH_Z14, "z14", ANVIL_ARCH_ZARCH, ZARCH_Z14, &sched_z13, LOOP_MAINFRAME_OOO },
    { ANVIL_CPU_ZARCH_Z15, "z15", ANVIL_ARCH_ZARCH, ZARCH_Z15, &sched_z13, LOOP_MAINFRAME_OOO },
    { ANVIL_CPU_ZARCH_Z16, "z16", ANVIL_ARCH_ZARCH, ZARCH_Z16, &sched_z13, LOOP_MAINFRAME_OOO },
    { ANVIL_CPU_ZARCH_Z17, "z17", ANVIL_ARCH_ZARCH,
        ZARCH_Z16 | ANVIL_FEATURE_ZARCH_VECTOR_ENH3 | ANVIL_FEATURE_ZARCH_MISCEXT4 | ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH3, &sched_z13, LOOP_MAINFRAME_OOO },

    /* ARM64: the sets clang 23 lists (--print-enabled-extensions for
     * -mcpu=X, and -march=X for the levels), restricted to the bits ANVIL
     * defines. */
    { ANVIL_CPU_ARM64_GENERIC, "generic", ANVIL_ARCH_ARM64, ANVIL_FEATURE_ARM64_NEON, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A53, "cortex-a53", ANVIL_ARCH_ARM64, ARM64_V8_CRYPTO, &sched_cortex_a53, LOOP_ARM_INORDER2 },
    { ANVIL_CPU_ARM64_CORTEX_A55, "cortex-a55", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_a55, LOOP_ARM_INORDER2 },
    { ANVIL_CPU_ARM64_CORTEX_A57, "cortex-a57", ANVIL_ARCH_ARM64, ARM64_V8_CRYPTO, &sched_cortex_a57, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A72, "cortex-a72", ANVIL_ARCH_ARM64, ARM64_V8_CRYPTO, &sched_cortex_a72, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A73, "cortex-a73", ANVIL_ARCH_ARM64, ARM64_V8_CRYPTO, &sched_cortex_a73, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A75, "cortex-a75", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_a73, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A76, "cortex-a76", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_a76, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A77, "cortex-a77", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_a76, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A78, "cortex-a78", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_a76, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_X1, "cortex-x1", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_x1, LOOP_CORTEX_A57 },
    /* Cryptography is optional on the Armv9 cores; LLVM leaves it off. */
    { ANVIL_CPU_ARM64_CORTEX_X2, "cortex-x2", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_x2, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_NEOVERSE_N1, "neoverse-n1", ANVIL_ARCH_ARM64, ARM64_V8_2_CORE, &sched_cortex_a76, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_NEOVERSE_V1, "neoverse-v1", ANVIL_ARCH_ARM64,
        ARM64_V8_2_CORE | ARM64_V8_4 | ANVIL_FEATURE_ARM64_JSCVT | ANVIL_FEATURE_ARM64_FCMA | ANVIL_FEATURE_ARM64_PAUTH |
        ANVIL_FEATURE_ARM64_FHM | ANVIL_FEATURE_ARM64_SHA3 | ANVIL_FEATURE_ARM64_SM4 | ANVIL_FEATURE_ARM64_BF16 |
        ANVIL_FEATURE_ARM64_I8MM | ANVIL_FEATURE_ARM64_SVE, &sched_cortex_x1, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_APPLE_M1, "apple-m1", ANVIL_ARCH_ARM64, ARM64_APPLE_M1, &sched_apple_m1, LOOP_ARM_NO_BUFFER },
    { ANVIL_CPU_ARM64_APPLE_M2, "apple-m2", ANVIL_ARCH_ARM64, ARM64_APPLE_M2, &sched_apple_m1, LOOP_ARM_NO_BUFFER },
    { ANVIL_CPU_ARM64_APPLE_M3, "apple-m3", ANVIL_ARCH_ARM64, ARM64_APPLE_M2, &sched_apple_m1, LOOP_ARM_NO_BUFFER },
    /* SME and SME2 without SVE outside streaming mode. */
    { ANVIL_CPU_ARM64_APPLE_M4, "apple-m4", ANVIL_ARCH_ARM64, ARM64_APPLE_M2 | ANVIL_FEATURE_ARM64_SME | ANVIL_FEATURE_ARM64_SME2, &sched_apple_m1, LOOP_ARM_NO_BUFFER },
    { ANVIL_CPU_ARM64_CORTEX_A510, "cortex-a510", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a510, LOOP_ARM_INORDER3 },
    { ANVIL_CPU_ARM64_CORTEX_A520, "cortex-a520", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a510, LOOP_ARM_INORDER3 },
    { ANVIL_CPU_ARM64_CORTEX_A710, "cortex-a710", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a710, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A715, "cortex-a715", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a710, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A720, "cortex-a720", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a710, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_A725, "cortex-a725", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a710, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_X3, "cortex-x3", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_x2, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_X4, "cortex-x4", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_x2, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_CORTEX_X925, "cortex-x925", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_x2, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_NEOVERSE_N2, "neoverse-n2", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a710, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_NEOVERSE_N3, "neoverse-n3", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_a710, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_NEOVERSE_V2, "neoverse-v2", ANVIL_ARCH_ARM64, ARM64_V9_CORE, &sched_cortex_x2, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_NEOVERSE_V3, "neoverse-v3", ANVIL_ARCH_ARM64, ARM64_V9_CORE | ANVIL_FEATURE_ARM64_LS64, &sched_cortex_x2, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_AMPERE1, "ampere1", ANVIL_ARCH_ARM64, ARM64_APPLE_M2, &sched_ampere1, LOOP_AMPERE1 },
    { ANVIL_CPU_ARM64_AMPERE1A, "ampere1a", ANVIL_ARCH_ARM64, ARM64_APPLE_M2 | ANVIL_FEATURE_ARM64_SM4, &sched_ampere1, LOOP_AMPERE1 },
    { ANVIL_CPU_ARM64_AMPERE1B, "ampere1b", ANVIL_ARCH_ARM64, ARM64_APPLE_M2 | ANVIL_FEATURE_ARM64_SM4 | ANVIL_FEATURE_ARM64_CSSC, &sched_ampere1, LOOP_AMPERE1 },
    { ANVIL_CPU_ARM64_ORYON1, "oryon-1", ANVIL_ARCH_ARM64, ARM64_APPLE_M2 | ANVIL_FEATURE_ARM64_SM4, &sched_oryon, LOOP_ARM_NO_BUFFER },
    { ANVIL_CPU_ARM64_V8_1A, "armv8.1-a", ANVIL_ARCH_ARM64, ARM64_V8_1, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_2A, "armv8.2-a", ANVIL_ARCH_ARM64, ARM64_V8_1, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_3A, "armv8.3-a", ANVIL_ARCH_ARM64, ARM64_V8_3, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_4A, "armv8.4-a", ANVIL_ARCH_ARM64, ARM64_V8_3 | ARM64_V8_4, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_5A, "armv8.5-a", ANVIL_ARCH_ARM64, ARM64_V8_5, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_6A, "armv8.6-a", ANVIL_ARCH_ARM64, ARM64_V8_6, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_7A, "armv8.7-a", ANVIL_ARCH_ARM64, ARM64_V8_6, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_8A, "armv8.8-a", ANVIL_ARCH_ARM64, ARM64_V8_6 | ANVIL_FEATURE_ARM64_MOPS, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V8_9A, "armv8.9-a", ANVIL_ARCH_ARM64, ARM64_V8_6 | ANVIL_FEATURE_ARM64_MOPS | ANVIL_FEATURE_ARM64_CSSC, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9A, "armv9-a", ANVIL_ARCH_ARM64, ARM64_V9, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9_1A, "armv9.1-a", ANVIL_ARCH_ARM64, ARM64_V9 | ARM64_V8_6, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9_2A, "armv9.2-a", ANVIL_ARCH_ARM64, ARM64_V9 | ARM64_V8_6, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9_3A, "armv9.3-a", ANVIL_ARCH_ARM64, ARM64_V9 | ARM64_V8_6 | ANVIL_FEATURE_ARM64_MOPS, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9_4A, "armv9.4-a", ANVIL_ARCH_ARM64, ARM64_V9_4, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9_5A, "armv9.5-a", ANVIL_ARCH_ARM64, ARM64_V9_4 | ANVIL_FEATURE_ARM64_CPA, NULL, LOOP_CORTEX_A57 },
    { ANVIL_CPU_ARM64_V9_6A, "armv9.6-a", ANVIL_ARCH_ARM64, ARM64_V9_4 | ANVIL_FEATURE_ARM64_CPA, NULL, LOOP_CORTEX_A57 },
    
    /* x86 32-bit */
    { ANVIL_CPU_X86_I386, "i386", ANVIL_ARCH_X86, 0, &sched_i386, LOOP_I386 },
    { ANVIL_CPU_X86_I486, "i486", ANVIL_ARCH_X86, ANVIL_FEATURE_X86_I486, &sched_i486, LOOP_I486 },
    { ANVIL_CPU_X86_PENTIUM, "pentium", ANVIL_ARCH_X86, ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8, &sched_p5, LOOP_P5 },
    { ANVIL_CPU_X86_PENTIUM_MMX, "pentium-mmx", ANVIL_ARCH_X86, ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX, &sched_p5, LOOP_P5 },
    { ANVIL_CPU_X86_PENTIUM_PRO, "pentium-pro", ANVIL_ARCH_X86, ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_CMOV, &sched_p6, LOOP_P6 },
    { ANVIL_CPU_X86_PENTIUM2, "pentium2", ANVIL_ARCH_X86, ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX | ANVIL_FEATURE_X86_CMOV,
        &sched_p6, LOOP_P6 },
    { ANVIL_CPU_X86_PENTIUM3, "pentium3", ANVIL_ARCH_X86, 
        ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX | ANVIL_FEATURE_X86_CMOV | ANVIL_FEATURE_X86_SSE, &sched_p6, LOOP_P6 },
    { ANVIL_CPU_X86_PENTIUM4, "pentium4", ANVIL_ARCH_X86, 
        ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX | ANVIL_FEATURE_X86_CMOV | ANVIL_FEATURE_X86_SSE | ANVIL_FEATURE_X86_SSE2, &sched_netburst, LOOP_NETBURST },
    { ANVIL_CPU_X86_K6, "k6", ANVIL_ARCH_X86, ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX, &sched_k6, LOOP_K6 },
    /* The K7 before the Athlon XP: 3DNow!, no SSE. */
    { ANVIL_CPU_X86_ATHLON, "athlon", ANVIL_ARCH_X86,
        ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX | ANVIL_FEATURE_X86_CMOV, &sched_k7, LOOP_K8 },
    { ANVIL_CPU_X86_ATHLON_XP, "athlon-xp", ANVIL_ARCH_X86,
        ANVIL_FEATURE_X86_I486 | ANVIL_FEATURE_X86_CX8 | ANVIL_FEATURE_X86_MMX | ANVIL_FEATURE_X86_CMOV | ANVIL_FEATURE_X86_SSE, &sched_k7, LOOP_K8 },
    
    /* x86-64: the -march feature sets of clang 23 and GCC 16 (the X86_*
     * groups above are the levels and generations they build on). */
    { ANVIL_CPU_X86_64_GENERIC, "x86-64", ANVIL_ARCH_X86_64, X86_BASE, NULL, LOOP_SANDY_BRIDGE },
    { ANVIL_CPU_X86_64_NOCONA, "nocona", ANVIL_ARCH_X86_64, X86_BASE | ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_CX16, &sched_netburst, LOOP_NETBURST },
    { ANVIL_CPU_X86_64_CORE2, "core2", ANVIL_ARCH_X86_64,
        X86_BASE | ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_SSSE3 | ANVIL_FEATURE_X86_CX16, &sched_core2, LOOP_CORE2 },
    { ANVIL_CPU_X86_64_NEHALEM, "nehalem", ANVIL_ARCH_X86_64, X86_V2, &sched_nehalem, LOOP_NEHALEM },
    { ANVIL_CPU_X86_64_WESTMERE, "westmere", ANVIL_ARCH_X86_64, X86_V2 | ANVIL_FEATURE_X86_PCLMUL, &sched_nehalem, LOOP_NEHALEM },
    { ANVIL_CPU_X86_64_SANDYBRIDGE, "sandybridge", ANVIL_ARCH_X86_64, X86_V2 | ANVIL_FEATURE_X86_PCLMUL | ANVIL_FEATURE_X86_AVX, &sched_sandybridge, LOOP_SANDY_BRIDGE },
    { ANVIL_CPU_X86_64_IVYBRIDGE, "ivybridge", ANVIL_ARCH_X86_64,
        X86_V2 | ANVIL_FEATURE_X86_PCLMUL | ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_F16C, &sched_sandybridge, LOOP_SANDY_BRIDGE },
    { ANVIL_CPU_X86_64_HASWELL, "haswell", ANVIL_ARCH_X86_64, X86_HASWELL, &sched_haswell, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_BROADWELL, "broadwell", ANVIL_ARCH_X86_64, X86_HASWELL | ANVIL_FEATURE_X86_ADX, &sched_haswell, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_SKYLAKE, "skylake", ANVIL_ARCH_X86_64, X86_SKYLAKE, &sched_skylake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_ICELAKE, "icelake-client", ANVIL_ARCH_X86_64, X86_ICELAKE, &sched_icelake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_ALDERLAKE, "alderlake", ANVIL_ARCH_X86_64, X86_ALDERLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    /* AMD as clang 23 and GCC 16 have them (k8, k8-sse3, amdfam10, bdver1,
     * bdver2).  The first K8 revisions: SSE3 and CMPXCHG16B came with
     * revision E (CX16 as clang lists it; GCC's k8-sse3 leaves it out). */
    { ANVIL_CPU_X86_64_K8, "k8", ANVIL_ARCH_X86_64, X86_BASE, &sched_k8, LOOP_K8 },
    { ANVIL_CPU_X86_64_K8_SSE3, "k8-sse3", ANVIL_ARCH_X86_64, X86_BASE | ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_CX16, &sched_k8, LOOP_K8 },
    /* Family 10h: SSE4a and ABM (popcnt, lzcnt), no SSSE3 or SSE4.1/4.2. */
    { ANVIL_CPU_X86_64_K10, "k10", ANVIL_ARCH_X86_64,
        X86_BASE | ANVIL_FEATURE_X86_SSE3 | ANVIL_FEATURE_X86_CX16 | ANVIL_FEATURE_X86_SSE4A | ANVIL_FEATURE_X86_POPCNT | ANVIL_FEATURE_X86_LZCNT, &sched_k8, LOOP_K8 },
    /* Family 15h models 00h to 0Fh: FMA4 only (FMA3, BMI1 and F16C came with
     * Piledriver), no MOVBE. */
    { ANVIL_CPU_X86_64_BULLDOZER, "bulldozer", ANVIL_ARCH_X86_64, X86_BULLDOZER, &sched_bulldozer, LOOP_BULLDOZER },
    /* Family 15h models 10h to 1Fh; still no MOVBE or BMI2. */
    { ANVIL_CPU_X86_64_PILEDRIVER, "piledriver", ANVIL_ARCH_X86_64,
        X86_BULLDOZER | ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_BMI1 | ANVIL_FEATURE_X86_F16C, &sched_bulldozer, LOOP_BULLDOZER },
    { ANVIL_CPU_X86_64_ZEN, "zen", ANVIL_ARCH_X86_64, X86_ZEN, &sched_zen, LOOP_ZEN },
    { ANVIL_CPU_X86_64_ZEN2, "zen2", ANVIL_ARCH_X86_64, X86_ZEN, &sched_zen, LOOP_ZEN },
    { ANVIL_CPU_X86_64_ZEN3, "zen3", ANVIL_ARCH_X86_64, X86_ZEN3, &sched_zen3, LOOP_ZEN3 },
    { ANVIL_CPU_X86_64_ZEN4, "zen4", ANVIL_ARCH_X86_64, X86_ZEN4, &sched_zen3, LOOP_ZEN4 },
    { ANVIL_CPU_X86_64_V2, "x86-64-v2", ANVIL_ARCH_X86_64, X86_V2, NULL, LOOP_SANDY_BRIDGE },
    { ANVIL_CPU_X86_64_V3, "x86-64-v3", ANVIL_ARCH_X86_64, X86_V3, NULL, LOOP_SANDY_BRIDGE },
    { ANVIL_CPU_X86_64_V4, "x86-64-v4", ANVIL_ARCH_X86_64, X86_V4, NULL, LOOP_SANDY_BRIDGE },
    { ANVIL_CPU_X86_64_SKYLAKE_AVX512, "skylake-avx512", ANVIL_ARCH_X86_64, X86_SKYLAKE_AVX512, &sched_skylake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_CASCADELAKE, "cascadelake", ANVIL_ARCH_X86_64, X86_SKYLAKE_AVX512 | ANVIL_FEATURE_X86_AVX512VNNI, &sched_skylake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_COOPERLAKE, "cooperlake", ANVIL_ARCH_X86_64,
        X86_SKYLAKE_AVX512 | ANVIL_FEATURE_X86_AVX512VNNI | ANVIL_FEATURE_X86_AVX512BF16, &sched_skylake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_ICELAKE_SERVER, "icelake-server", ANVIL_ARCH_X86_64, X86_ICELAKE, &sched_icelake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_TIGERLAKE, "tigerlake", ANVIL_ARCH_X86_64, X86_ICELAKE, &sched_icelake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_ROCKETLAKE, "rocketlake", ANVIL_ARCH_X86_64, X86_ICELAKE, &sched_icelake, LOOP_HASWELL },
    { ANVIL_CPU_X86_64_SAPPHIRERAPIDS, "sapphirerapids", ANVIL_ARCH_X86_64, X86_SAPPHIRERAPIDS, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_EMERALDRAPIDS, "emeraldrapids", ANVIL_ARCH_X86_64, X86_SAPPHIRERAPIDS, &sched_goldencove, LOOP_GOLDEN_COVE },
    /* AVX10.1 as GCC 16 and Intel list it; clang 23 leaves the bit off
     * (the instructions are the Sapphire Rapids set either way). */
    { ANVIL_CPU_X86_64_GRANITERAPIDS, "graniterapids", ANVIL_ARCH_X86_64, X86_SAPPHIRERAPIDS | ANVIL_FEATURE_X86_AVX10_1, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_DIAMONDRAPIDS, "diamondrapids", ANVIL_ARCH_X86_64,
        X86_SAPPHIRERAPIDS | ANVIL_FEATURE_X86_AVX10_2 | ANVIL_FEATURE_X86_AVX10_1 | ANVIL_FEATURE_X86_AVXIFMA |
        ANVIL_FEATURE_X86_AVXVNNIINT8 | ANVIL_FEATURE_X86_CMPCCXADD | ANVIL_FEATURE_X86_APX, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_RAPTORLAKE, "raptorlake", ANVIL_ARCH_X86_64, X86_ALDERLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_METEORLAKE, "meteorlake", ANVIL_ARCH_X86_64, X86_ALDERLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_ARROWLAKE, "arrowlake", ANVIL_ARCH_X86_64, X86_ARROWLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_ARROWLAKE_S, "arrowlake-s", ANVIL_ARCH_X86_64, X86_ARROWLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_LUNARLAKE, "lunarlake", ANVIL_ARCH_X86_64, X86_ARROWLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_PANTHERLAKE, "pantherlake", ANVIL_ARCH_X86_64, X86_ARROWLAKE, &sched_goldencove, LOOP_GOLDEN_COVE },
    { ANVIL_CPU_X86_64_SIERRAFOREST, "sierraforest", ANVIL_ARCH_X86_64, X86_ARROWLAKE, &sched_crestmont, LOOP_INTEL_ECORE },
    { ANVIL_CPU_X86_64_CLEARWATERFOREST, "clearwaterforest", ANVIL_ARCH_X86_64, X86_ARROWLAKE, &sched_crestmont, LOOP_INTEL_ECORE },
    { ANVIL_CPU_X86_64_ZEN5, "zen5", ANVIL_ARCH_X86_64, X86_ZEN4 | ANVIL_FEATURE_X86_AVXVNNI, &sched_zen5, LOOP_ZEN4 },

    /* Motorola 68000 family and ColdFire */
    { ANVIL_CPU_M68K_68000, "68000", ANVIL_ARCH_M68K, 0, &sched_m68000, LOOP_M68K },
    { ANVIL_CPU_M68K_68010, "68010", ANVIL_ARCH_M68K, 0, &sched_m68000, LOOP_M68K },
    { ANVIL_CPU_M68K_68020, "68020", ANVIL_ARCH_M68K, M68K_68020, &sched_m68020, LOOP_M68K },
    { ANVIL_CPU_M68K_68030, "68030", ANVIL_ARCH_M68K, M68K_68020, &sched_m68020, LOOP_M68K },
    { ANVIL_CPU_M68K_68040, "68040", ANVIL_ARCH_M68K, M68K_68020 | ANVIL_FEATURE_M68K_FPU_ROUNDING, &sched_m68040, LOOP_M68K },
    /* The 68060 traps the 64-bit products (the kernel emulates them). */
    { ANVIL_CPU_M68K_68060, "68060", ANVIL_ARCH_M68K, (M68K_68020 & ~ANVIL_FEATURE_M68K_MUL64) | ANVIL_FEATURE_M68K_FPU_ROUNDING, &sched_m68060, LOOP_M68K },
    /* CPU32: the 68020's integer set without cas, bit fields, the FPU, or
     * word accesses at odd addresses. */
    { ANVIL_CPU_M68K_CPU32, "cpu32", ANVIL_ARCH_M68K,
        ANVIL_FEATURE_M68K_MUL32 | ANVIL_FEATURE_M68K_MUL64 | ANVIL_FEATURE_M68K_DIV32 | ANVIL_FEATURE_M68K_EXTB | ANVIL_FEATURE_M68K_SCALED_INDEX |
            ANVIL_FEATURE_M68K_SCALED_INDEX8 | ANVIL_FEATURE_M68K_BARREL_SHIFT, &sched_m68020, LOOP_M68K },
    { ANVIL_CPU_M68K_5206, "5206", ANVIL_ARCH_M68K, M68K_COLDFIRE, &sched_cfv2, LOOP_M68K },
    { ANVIL_CPU_M68K_5208, "5208", ANVIL_ARCH_M68K, M68K_COLDFIRE | ANVIL_FEATURE_M68K_DIV32, &sched_cfv2, LOOP_M68K },
    { ANVIL_CPU_M68K_5475, "5475", ANVIL_ARCH_M68K,
        M68K_COLDFIRE | ANVIL_FEATURE_M68K_DIV32 | ANVIL_FEATURE_M68K_ISA_B | ANVIL_FEATURE_M68K_FPU | ANVIL_FEATURE_M68K_FPU_ROUNDING |
            ANVIL_FEATURE_M68K_SCALED_INDEX8, &sched_cfv4e, LOOP_M68K },

    /* Sentinel */
    { 0, NULL, 0, 0, NULL, LOOP_UNKNOWN }
};

/* The models whose loop alignment differs from their architecture's
 * loop_align: bytes (1: none) and the most padding (0: any).  ARM64 as
 * LLVM's AArch64Subtarget.cpp has it (PrefLoopLogAlignment and
 * MaxBytesForLoopAlignment); the e500mc aligns as the 64-bit PowerPC
 * cores do (LLVM's PPCISelLowering.cpp, GCC's
 * rs6000_align_branch_targets). */
static const struct {
    anvil_cpu_model_t model;
    uint16_t bytes;
    uint16_t max_skip;
} loop_alignment_table[] = {
    { ANVIL_CPU_ARM64_CORTEX_A53, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A55, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A57, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A72, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A73, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A75, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A510, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A520, 16, 8 },
    { ANVIL_CPU_ARM64_CORTEX_A76, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_A77, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_A78, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_X1, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_X2, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_X3, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_X4, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_X925, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_A710, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_A715, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_A720, 32, 16 },
    { ANVIL_CPU_ARM64_CORTEX_A725, 32, 16 },
    { ANVIL_CPU_ARM64_NEOVERSE_N1, 32, 16 },
    { ANVIL_CPU_ARM64_NEOVERSE_N2, 32, 16 },
    { ANVIL_CPU_ARM64_NEOVERSE_N3, 32, 16 },
    { ANVIL_CPU_ARM64_NEOVERSE_V1, 32, 16 },
    { ANVIL_CPU_ARM64_NEOVERSE_V2, 32, 16 },
    { ANVIL_CPU_ARM64_NEOVERSE_V3, 32, 16 },
    { ANVIL_CPU_ARM64_AMPERE1, 64, 0 },
    { ANVIL_CPU_ARM64_AMPERE1A, 64, 0 },
    { ANVIL_CPU_ARM64_AMPERE1B, 64, 0 },
    { ANVIL_CPU_ARM64_APPLE_M1, 1, 0 },
    { ANVIL_CPU_ARM64_APPLE_M2, 1, 0 },
    { ANVIL_CPU_ARM64_APPLE_M3, 1, 0 },
    { ANVIL_CPU_ARM64_APPLE_M4, 1, 0 },
    { ANVIL_CPU_ARM64_ORYON1, 1, 0 },
    { ANVIL_CPU_PPC_E500MC, 16, 0 },
};

/* Find CPU model info */
static const cpu_model_info_t *find_cpu_model_info(anvil_cpu_model_t model)
{
    for (size_t i = 0; cpu_model_table[i].name != NULL; i++) {
        if (cpu_model_table[i].model == model) {
            return &cpu_model_table[i];
        }
    }
    return NULL;
}

/* Other names of models, as other compilers spell them. */
static const struct {
    anvil_cpu_model_t model;
    const char *name;
} cpu_model_aliases[] = {
    { ANVIL_CPU_X86_64_ICELAKE, "icelake" },
    { ANVIL_CPU_X86_64_K10, "amdfam10" },
    { ANVIL_CPU_X86_64_BULLDOZER, "bdver1" },
    { ANVIL_CPU_X86_64_PILEDRIVER, "bdver2" },
    { ANVIL_CPU_X86_64_ZEN, "znver1" },
    { ANVIL_CPU_X86_64_ZEN2, "znver2" },
    { ANVIL_CPU_X86_64_ZEN3, "znver3" },
    { ANVIL_CPU_X86_64_ZEN4, "znver4" },
    { ANVIL_CPU_X86_64_ZEN5, "znver5" },
    { ANVIL_CPU_ARM64_GENERIC, "armv8-a" },
    { ANVIL_CPU_PPC_G3, "750" },
    { ANVIL_CPU_PPC_G4, "7400" },
    { ANVIL_CPU_PPC_G4E, "7450" },
    { ANVIL_CPU_PPC_603, "603e" },
    { ANVIL_CPU_PPC_604, "604e" },
    { ANVIL_CPU_ZARCH_ZEC12, "zEC12" },
    /* GCC's architecture levels (-march=archN). */
    { ANVIL_CPU_ZARCH_Z900, "arch5" },
    { ANVIL_CPU_ZARCH_Z990, "arch6" },
    { ANVIL_CPU_ZARCH_Z9, "arch7" },
    { ANVIL_CPU_ZARCH_Z10, "arch8" },
    { ANVIL_CPU_ZARCH_Z196, "arch9" },
    { ANVIL_CPU_ZARCH_ZEC12, "arch10" },
    { ANVIL_CPU_ZARCH_Z13, "arch11" },
    { ANVIL_CPU_ZARCH_Z14, "arch12" },
    { ANVIL_CPU_ZARCH_Z15, "arch13" },
    { ANVIL_CPU_ZARCH_Z16, "arch14" },
    { ANVIL_CPU_ZARCH_Z17, "arch15" },
};

/* Every feature of a family: its name (as clang and GCC spell it where
 * they have one) and the features it needs (the instructions extend
 * theirs); FEATURE_IN for one only some modes of the family have, MODE for
 * the feature those modes are. */
#define FEATURE(bit, spelling, base) { .name = spelling, .feature = bit, .needs = base }
#define FEATURE_IN(bit, spelling, base, modes) { .name = spelling, .feature = bit, .needs = base, .archs = modes }
#define MODE(bit, spelling, base, modes) { .name = spelling, .feature = bit, .needs = base, .archs = modes, .mode = true }
/* Encodings that exist in 64-bit mode only. */
#define X86_64_ONLY (1u << ANVIL_ARCH_X86_64)
/* z/Architecture mode only: ESA/390 code on such a CPU has 32-bit registers. */
#define ZARCH_ONLY (1u << ANVIL_ARCH_ZARCH)
/* 64-bit PowerPC modes only: 32-bit code keeps the low words of the registers. */
#define PPC64_ONLY ((1u << ANVIL_ARCH_PPC64) | (1u << ANVIL_ARCH_PPC64LE))

static const anvil_cpu_feature_info_t x86_features[] = {
    FEATURE(ANVIL_FEATURE_X86_I486, "i486", 0),
    FEATURE(ANVIL_FEATURE_X86_CX8, "cx8", ANVIL_FEATURE_X86_I486),
    FEATURE_IN(ANVIL_FEATURE_X86_CX16, "cx16", ANVIL_FEATURE_X86_CX8, X86_64_ONLY),
    FEATURE(ANVIL_FEATURE_X86_CMOV, "cmov", 0),
    FEATURE(ANVIL_FEATURE_X86_MMX, "mmx", 0),
    FEATURE(ANVIL_FEATURE_X86_SSE, "sse", 0),
    FEATURE(ANVIL_FEATURE_X86_SSE2, "sse2", ANVIL_FEATURE_X86_SSE),
    FEATURE(ANVIL_FEATURE_X86_SSE3, "sse3", ANVIL_FEATURE_X86_SSE2),
    FEATURE(ANVIL_FEATURE_X86_SSSE3, "ssse3", ANVIL_FEATURE_X86_SSE3),
    FEATURE(ANVIL_FEATURE_X86_SSE41, "sse4.1", ANVIL_FEATURE_X86_SSSE3),
    FEATURE(ANVIL_FEATURE_X86_SSE42, "sse4.2", ANVIL_FEATURE_X86_SSE41),
    FEATURE(ANVIL_FEATURE_X86_SSE4A, "sse4a", ANVIL_FEATURE_X86_SSE3),
    FEATURE(ANVIL_FEATURE_X86_POPCNT, "popcnt", 0),
    FEATURE(ANVIL_FEATURE_X86_LZCNT, "lzcnt", 0),
    FEATURE(ANVIL_FEATURE_X86_BMI1, "bmi", 0),
    FEATURE(ANVIL_FEATURE_X86_BMI2, "bmi2", 0),
    FEATURE(ANVIL_FEATURE_X86_MOVBE, "movbe", 0),
    FEATURE(ANVIL_FEATURE_X86_ADX, "adx", 0),
    FEATURE(ANVIL_FEATURE_X86_AES, "aes", ANVIL_FEATURE_X86_SSE2),
    FEATURE(ANVIL_FEATURE_X86_PCLMUL, "pclmul", ANVIL_FEATURE_X86_SSE2),
    FEATURE(ANVIL_FEATURE_X86_SHA, "sha", ANVIL_FEATURE_X86_SSE2),
    FEATURE(ANVIL_FEATURE_X86_GFNI, "gfni", ANVIL_FEATURE_X86_SSE2),
    FEATURE(ANVIL_FEATURE_X86_AVX, "avx", ANVIL_FEATURE_X86_SSE42),
    FEATURE(ANVIL_FEATURE_X86_AVX2, "avx2", ANVIL_FEATURE_X86_AVX),
    FEATURE(ANVIL_FEATURE_X86_FMA, "fma", ANVIL_FEATURE_X86_AVX),
    FEATURE(ANVIL_FEATURE_X86_F16C, "f16c", ANVIL_FEATURE_X86_AVX),
    FEATURE(ANVIL_FEATURE_X86_VAES, "vaes", ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_AES),
    FEATURE(ANVIL_FEATURE_X86_VPCLMULQDQ, "vpclmulqdq", ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_PCLMUL),
    FEATURE(ANVIL_FEATURE_X86_AVXVNNI, "avxvnni", ANVIL_FEATURE_X86_AVX2),
    FEATURE(ANVIL_FEATURE_X86_AVXIFMA, "avxifma", ANVIL_FEATURE_X86_AVX2),
    FEATURE(ANVIL_FEATURE_X86_AVXVNNIINT8, "avxvnniint8", ANVIL_FEATURE_X86_AVX2),
    FEATURE(ANVIL_FEATURE_X86_AVX512F, "avx512f", ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_F16C),
    FEATURE(ANVIL_FEATURE_X86_AVX512CD, "avx512cd", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512BW, "avx512bw", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512DQ, "avx512dq", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512VL, "avx512vl", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512VNNI, "avx512vnni", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512IFMA, "avx512ifma", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512VPOPCNTDQ, "avx512vpopcntdq", ANVIL_FEATURE_X86_AVX512F),
    FEATURE(ANVIL_FEATURE_X86_AVX512BF16, "avx512bf16", ANVIL_FEATURE_X86_AVX512BW),
    FEATURE(ANVIL_FEATURE_X86_AVX512FP16, "avx512fp16", ANVIL_FEATURE_X86_AVX512BW),
    FEATURE(ANVIL_FEATURE_X86_AVX512VBMI, "avx512vbmi", ANVIL_FEATURE_X86_AVX512BW),
    FEATURE(ANVIL_FEATURE_X86_AVX512VBMI2, "avx512vbmi2", ANVIL_FEATURE_X86_AVX512BW),
    FEATURE(ANVIL_FEATURE_X86_AVX512BITALG, "avx512bitalg", ANVIL_FEATURE_X86_AVX512BW),
    FEATURE(ANVIL_FEATURE_X86_AVX10_1, "avx10.1", X86_AVX512_SAPPHIRERAPIDS),
    FEATURE(ANVIL_FEATURE_X86_AVX10_2, "avx10.2", ANVIL_FEATURE_X86_AVX10_1),
    FEATURE_IN(ANVIL_FEATURE_X86_APX, "apxf", 0, X86_64_ONLY),
    FEATURE_IN(ANVIL_FEATURE_X86_CMPCCXADD, "cmpccxadd", 0, X86_64_ONLY),
    { .name = NULL }
};

static const anvil_cpu_feature_info_t ppc_features[] = {
    FEATURE(ANVIL_FEATURE_PPC_64BIT, "64bit", 0),
    MODE(ANVIL_FEATURE_PPC_64BIT_MODE, "64bit-mode", ANVIL_FEATURE_PPC_64BIT, PPC64_ONLY),
    FEATURE(ANVIL_FEATURE_PPC_FSQRT, "fsqrt", 0),
    FEATURE(ANVIL_FEATURE_PPC_FPCVT, "fpcvt", 0),
    FEATURE(ANVIL_FEATURE_PPC_MFTB, "mftb", 0),
    FEATURE(ANVIL_FEATURE_PPC_FPRND, "fprnd", 0),
    FEATURE(ANVIL_FEATURE_PPC_CMPB, "cmpb", 0),
    FEATURE(ANVIL_FEATURE_PPC_POPCNTB, "popcntb", 0),
    FEATURE(ANVIL_FEATURE_PPC_POPCNTD, "popcntd", ANVIL_FEATURE_PPC_POPCNTB),
    FEATURE(ANVIL_FEATURE_PPC_ISEL, "isel", 0),
    FEATURE(ANVIL_FEATURE_PPC_LDBRX, "ldbrx", 0),
    FEATURE(ANVIL_FEATURE_PPC_FCPSGN, "fcpsgn", 0),
    FEATURE(ANVIL_FEATURE_PPC_DFP, "dfp", 0),
    FEATURE(ANVIL_FEATURE_PPC_HTM, "htm", 0),
    FEATURE(ANVIL_FEATURE_PPC_ISA207, "isa-v207-instructions", 0),
    FEATURE(ANVIL_FEATURE_PPC_ISA300, "isa-v30-instructions", ANVIL_FEATURE_PPC_ISA207),
    FEATURE(ANVIL_FEATURE_PPC_ISA310, "isa-v31-instructions", ANVIL_FEATURE_PPC_ISA300),
    FEATURE(ANVIL_FEATURE_PPC_ALTIVEC, "altivec", 0),
    FEATURE(ANVIL_FEATURE_PPC_VSX, "vsx", ANVIL_FEATURE_PPC_ALTIVEC),
    FEATURE(ANVIL_FEATURE_PPC_POWER8_VEC, "power8-vector", ANVIL_FEATURE_PPC_VSX),
    FEATURE(ANVIL_FEATURE_PPC_POWER9_VEC, "power9-vector", ANVIL_FEATURE_PPC_POWER8_VEC),
    FEATURE(ANVIL_FEATURE_PPC_GFXOPT, "gfxopt", 0),
    FEATURE(ANVIL_FEATURE_PPC_MFOCRF, "mfocrf", 0),
    FEATURE(ANVIL_FEATURE_PPC_LFIWAX, "lfiwax", 0),
    FEATURE(ANVIL_FEATURE_PPC_DIRECT_MOVE, "direct-move", ANVIL_FEATURE_PPC_VSX),
    FEATURE(ANVIL_FEATURE_PPC_PARTWORD_ATOMICS, "partword-atomics", 0),
    FEATURE(ANVIL_FEATURE_PPC_POWER10_VEC, "power10-vector", ANVIL_FEATURE_PPC_POWER9_VEC),
    FEATURE(ANVIL_FEATURE_PPC_MMA, "mma", ANVIL_FEATURE_PPC_POWER10_VEC),
    FEATURE(ANVIL_FEATURE_PPC_PREFIXED, "prefixed", 0),
    FEATURE(ANVIL_FEATURE_PPC_PCREL, "pcrel", ANVIL_FEATURE_PPC_PREFIXED),
    { .name = NULL }
};

static const anvil_cpu_feature_info_t no_features[] = {
    { .name = NULL }
};

static const anvil_cpu_feature_info_t zarch_features[] = {
    FEATURE(ANVIL_FEATURE_ZARCH_IMMREL, "immediate-relative", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_BFP, "bfp", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_LONGDISP, "long-displacement", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_HFP_EXT, "hfp-extensions", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_EIMM, "extended-immediate", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_DFP, "dfp", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_GIE, "general-instructions-extension", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_DISTINCT, "distinct-ops", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_HIGHWORD, "high-word", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_INTERLOCKED, "interlocked-access1", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_LOADSTORE, "load-store-on-cond", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_POPCOUNT, "population-count", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_MISCEXT, "miscellaneous-extensions", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_MISCEXT2, "miscellaneous-extensions-2", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_MISCEXT3, "miscellaneous-extensions-3", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR, "vector", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_ENH1, "vector-enhancements-1", ANVIL_FEATURE_ZARCH_VECTOR),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_ENH2, "vector-enhancements-2", ANVIL_FEATURE_ZARCH_VECTOR_ENH1),
    FEATURE(ANVIL_FEATURE_ZARCH_NNPA, "nnp-assist", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_FPEXT, "fp-extension", ANVIL_FEATURE_ZARCH_BFP),
    FEATURE(ANVIL_FEATURE_ZARCH_LOADSTORE2, "load-store-on-cond-2", ANVIL_FEATURE_ZARCH_LOADSTORE),
    FEATURE(ANVIL_FEATURE_ZARCH_INTERLOCKED2, "interlocked-access2", ANVIL_FEATURE_ZARCH_INTERLOCKED),
    FEATURE(ANVIL_FEATURE_ZARCH_HFPM, "hfp-multiply-add", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_EXECUTE_EXT, "execute-extensions", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_STRING, "string", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_CMPMVE, "compare-and-move-extended", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_DFP_ZONED, "dfp-zoned-conversion", ANVIL_FEATURE_ZARCH_DFP),
    FEATURE(ANVIL_FEATURE_ZARCH_DFP_PACKED, "dfp-packed-conversion", ANVIL_FEATURE_ZARCH_DFP),
    FEATURE(ANVIL_FEATURE_ZARCH_LZRB, "load-and-zero-rightmost-byte", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_PD, "vector-packed-decimal", ANVIL_FEATURE_ZARCH_VECTOR),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH, "vector-packed-decimal-enhancement", ANVIL_FEATURE_ZARCH_VECTOR_PD),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH2, "vector-packed-decimal-enhancement-2", ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH3, "vector-packed-decimal-enhancement-3", ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH2),
    FEATURE(ANVIL_FEATURE_ZARCH_VECTOR_ENH3, "vector-enhancements-3", ANVIL_FEATURE_ZARCH_VECTOR_ENH2),
    FEATURE(ANVIL_FEATURE_ZARCH_MISCEXT4, "miscellaneous-extensions-4", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_FPR_GR, "fpr-gr-transfer", 0),
    FEATURE(ANVIL_FEATURE_ZARCH_FAST_SERIAL, "fast-serialization", 0),
    MODE(ANVIL_FEATURE_ZARCH_64BIT, "64bit", 0, ZARCH_ONLY),
    { .name = NULL }
};

/* ARM64 features the assembler must be told of carry the name clang's
 * and GNU as's `.arch_extension` take (`.arch armv8-a` is the base); the
 * others have no instructions of their own (LSE2, BTI's hints), or no
 * name both assemblers accept. A row whose instructions the printer emits
 * is marked printed: the module header then announces its extension. */
#define ARM64_FEATURE(bit, spelling, base, extension, emitted) \
    { .name = spelling, .feature = bit, .needs = base, .assembler_extension = extension, .printed = emitted }

static const anvil_cpu_feature_info_t arm64_features[] = {
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_NEON, "simd", 0, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_CRC32, "crc", 0, "crc", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_AES, "aes", ANVIL_FEATURE_ARM64_NEON, "aes", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SHA1, "sha1", ANVIL_FEATURE_ARM64_NEON, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SHA256, "sha2", ANVIL_FEATURE_ARM64_SHA1, "sha2", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SHA3, "sha3", ANVIL_FEATURE_ARM64_SHA256, "sha3", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SM4, "sm4", ANVIL_FEATURE_ARM64_NEON, "sm4", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_ATOMICS, "lse", 0, "lse", true),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_LSE2, "lse2", 0, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_RCPC, "rcpc", 0, "rcpc", true),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_RCPC2, "rcpc2", ANVIL_FEATURE_ARM64_RCPC, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_RCPC3, "rcpc3", ANVIL_FEATURE_ARM64_RCPC2, "rcpc3", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_RDM, "rdm", ANVIL_FEATURE_ARM64_NEON, "rdma", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_FP16, "fp16", 0, "fp16", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_FHM, "fp16fml", ANVIL_FEATURE_ARM64_FP16 | ANVIL_FEATURE_ARM64_NEON, "fp16fml", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_DOTPROD, "dotprod", ANVIL_FEATURE_ARM64_NEON, "dotprod", true),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_JSCVT, "jscvt", 0, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_FCMA, "fcma", ANVIL_FEATURE_ARM64_NEON, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_BF16, "bf16", ANVIL_FEATURE_ARM64_NEON, "bf16", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_I8MM, "i8mm", ANVIL_FEATURE_ARM64_NEON, "i8mm", true),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_FLAGM, "flagm", 0, "flagm", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_FRINTTS, "frintts", 0, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_PAUTH, "pauth", 0, "pauth", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_BTI, "bti", 0, NULL, false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_CSSC, "cssc", 0, "cssc", true),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_MOPS, "mops", 0, "mops", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_LS64, "ls64", 0, "ls64", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_CPA, "cpa", 0, "cpa", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SVE, "sve", ANVIL_FEATURE_ARM64_FP16, "sve", true),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SVE2, "sve2", ANVIL_FEATURE_ARM64_SVE, "sve2", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SVE2P1, "sve2p1", ANVIL_FEATURE_ARM64_SVE2, "sve2p1", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SVE_BITPERM, "sve2-bitperm", ANVIL_FEATURE_ARM64_SVE2, "sve2-bitperm", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SME, "sme", ANVIL_FEATURE_ARM64_BF16 | ANVIL_FEATURE_ARM64_FP16, "sme", false),
    ARM64_FEATURE(ANVIL_FEATURE_ARM64_SME2, "sme2", ANVIL_FEATURE_ARM64_SME, "sme2", false),
    { .name = NULL }
};

#undef ARM64_FEATURE

static const anvil_cpu_feature_info_t m68k_features[] = {
    FEATURE(ANVIL_FEATURE_M68K_MUL32, "mul32", 0),
    FEATURE(ANVIL_FEATURE_M68K_MUL64, "mul64", ANVIL_FEATURE_M68K_MUL32),
    FEATURE(ANVIL_FEATURE_M68K_DIV32, "div32", 0),
    FEATURE(ANVIL_FEATURE_M68K_EXTB, "extb", 0),
    FEATURE(ANVIL_FEATURE_M68K_FPU, "fpu", 0),
    FEATURE(ANVIL_FEATURE_M68K_FPU_ROUNDING, "fpu-rounding", ANVIL_FEATURE_M68K_FPU),
    FEATURE(ANVIL_FEATURE_M68K_COLDFIRE, "coldfire", 0),
    FEATURE(ANVIL_FEATURE_M68K_ISA_B, "isa-b", ANVIL_FEATURE_M68K_COLDFIRE),
    FEATURE(ANVIL_FEATURE_M68K_CAS, "cas", 0),
    FEATURE(ANVIL_FEATURE_M68K_UNALIGNED, "unaligned", 0),
    FEATURE(ANVIL_FEATURE_M68K_SCALED_INDEX, "scaled-index", 0),
    FEATURE(ANVIL_FEATURE_M68K_SCALED_INDEX8, "scaled-index8", ANVIL_FEATURE_M68K_SCALED_INDEX),
    FEATURE(ANVIL_FEATURE_M68K_BARREL_SHIFT, "barrel-shift", 0),
    { .name = NULL }
};

#undef FEATURE
#undef FEATURE_IN
#undef MODE
#undef X86_64_ONLY
#undef ZARCH_ONLY
#undef PPC64_ONLY

/* The architectures sharing one feature namespace, and its features. */
static const struct {
    unsigned archs;
    const anvil_cpu_feature_info_t *features;
} cpu_families[] = {
    { (1u << ANVIL_ARCH_X86) | (1u << ANVIL_ARCH_X86_64), x86_features },
    { (1u << ANVIL_ARCH_PPC32) | (1u << ANVIL_ARCH_PPC64) | (1u << ANVIL_ARCH_PPC64LE), ppc_features },
    /* The facilities ANVIL models begin with ESA/390: S/370 and S/370-XA
     * take none. */
    { (1u << ANVIL_ARCH_S370) | (1u << ANVIL_ARCH_S370_XA), no_features },
    { (1u << ANVIL_ARCH_S390) | (1u << ANVIL_ARCH_ZARCH), zarch_features },
    { 1u << ANVIL_ARCH_ARM64, arm64_features },
    { 1u << ANVIL_ARCH_M68K, m68k_features },
};

/* `arch` as a bit of an architecture mask (0: no architecture). */
static unsigned cpu_arch_bit(anvil_arch_t arch)
{
    return (unsigned)arch < ANVIL_ARCH_COUNT ? 1u << arch : 0;
}

const anvil_cpu_feature_info_t *anvil_cpu_feature_table(anvil_arch_t arch)
{
    for (size_t i = 0; i < sizeof cpu_families / sizeof cpu_families[0]; i++) {
        if (cpu_families[i].archs & cpu_arch_bit(arch))
            return cpu_families[i].features;
    }
    return NULL;
}

/* With every feature the ones in `features` need. */
static anvil_cpu_features_t cpu_features_closed_up(const anvil_cpu_feature_info_t *table, anvil_cpu_features_t features)
{
    bool grew = table != NULL;
    while (grew) {
        grew = false;
        for (const anvil_cpu_feature_info_t *entry = table; entry->name; entry++) {
            if ((features & entry->feature) && (entry->needs & ~features)) {
                features |= entry->needs;
                grew = true;
            }
        }
    }
    return features;
}

/* With every feature that needs one in `features`. */
static anvil_cpu_features_t cpu_features_closed_down(const anvil_cpu_feature_info_t *table, anvil_cpu_features_t features)
{
    bool grew = table != NULL;
    while (grew) {
        grew = false;
        for (const anvil_cpu_feature_info_t *entry = table; entry->name; entry++) {
            if ((entry->needs & features) && !(features & entry->feature)) {
                features |= entry->feature;
                grew = true;
            }
        }
    }
    return features;
}

anvil_cpu_features_t anvil_cpu_features_needed(anvil_arch_t arch, anvil_cpu_features_t features)
{
    return cpu_features_closed_up(anvil_cpu_feature_table(arch), features);
}

anvil_cpu_features_t anvil_cpu_features_dependent(anvil_arch_t arch, anvil_cpu_features_t features)
{
    return cpu_features_closed_down(anvil_cpu_feature_table(arch), features);
}

/* The features of the family that one of the architectures in `modes` (a
 * mask of their bits) has; a row naming no architecture is in every mode. */
static anvil_cpu_features_t cpu_features_in_modes(const anvil_cpu_feature_info_t *table, unsigned modes)
{
    anvil_cpu_features_t mask = 0;
    for (; table && table->name; table++) {
        if (!table->archs || (table->archs & modes))
            mask |= table->feature;
    }
    return mask;
}

/* The model's features and the enabled ones with everything they need,
 * less the disabled ones and everything that needs them: removing a
 * feature removes the extensions built on it, whichever list named them. */
void anvil_update_cpu_features(anvil_ctx_t *ctx)
{
    const cpu_model_info_t *info = find_cpu_model_info(ctx->cpu_model);
    const anvil_cpu_feature_info_t *table = anvil_cpu_feature_table(ctx->arch);
    anvil_cpu_features_t wanted = cpu_features_closed_up(table, (info ? info->features : 0) | ctx->features_enabled);
    /* A model of a wider mode keeps only what the context's mode has. */
    anvil_cpu_features_t absent = cpu_features_in_modes(table, ~0u) & ~cpu_features_in_modes(table, cpu_arch_bit(ctx->arch));
    ctx->cpu_features = wanted & ~cpu_features_closed_down(table, ctx->features_disabled | absent);
}

/* ============================================================================
 * Public CPU-model accessors (also used by the ctx_* setters in context.c).
 * ============================================================================ */

/* A CPU model runs code for its own architecture and, in the same family,
 * for the narrower or other-endian modes its implementations provide:
 * x86-64 CPUs run i386 code, 64-bit PowerPC CPUs run 32-bit and
 * little-endian code, z/Architecture CPUs run ESA/390 code. */
bool anvil_cpu_arch_runs(anvil_arch_t model_arch, anvil_arch_t arch)
{
    if (model_arch == arch)
        return true;
    switch (model_arch) {
    case ANVIL_ARCH_X86_64:
        return arch == ANVIL_ARCH_X86;
    case ANVIL_ARCH_PPC64:
        return arch == ANVIL_ARCH_PPC32 || arch == ANVIL_ARCH_PPC64LE;
    case ANVIL_ARCH_ZARCH:
        return arch == ANVIL_ARCH_S390;
    default:
        return false;
    }
}

bool anvil_cpu_model_lookup(anvil_arch_t arch, const char *name, anvil_cpu_model_t *cpu)
{
    if (!name || !cpu)
        return false;
    for (size_t i = 0; cpu_model_table[i].name != NULL; i++) {
        if (strcmp(cpu_model_table[i].name, name) == 0 && anvil_cpu_arch_runs(cpu_model_table[i].arch, arch)) {
            *cpu = cpu_model_table[i].model;
            return true;
        }
    }
    for (size_t i = 0; i < sizeof cpu_model_aliases / sizeof cpu_model_aliases[0]; i++) {
        const cpu_model_info_t *info = find_cpu_model_info(cpu_model_aliases[i].model);
        if (strcmp(cpu_model_aliases[i].name, name) == 0 && info && anvil_cpu_arch_runs(info->arch, arch)) {
            *cpu = info->model;
            return true;
        }
    }
    return false;
}

bool anvil_cpu_feature_lookup(anvil_arch_t arch, const char *name, anvil_cpu_features_t *feature)
{
    const anvil_cpu_feature_info_t *table = anvil_cpu_feature_table(arch);
    if (!table || !name || !feature)
        return false;
    for (; table->name; table++) {
        if (strcmp(table->name, name) == 0 && (table->feature & anvil_cpu_arch_feature_mask(arch))) {
            *feature = table->feature;
            return true;
        }
    }
    return false;
}

const char *anvil_cpu_feature_name(anvil_arch_t arch, anvil_cpu_features_t feature)
{
    const anvil_cpu_feature_info_t *table = anvil_cpu_feature_table(arch);
    for (; table && table->name; table++) {
        if (table->feature == feature && (feature & anvil_cpu_arch_feature_mask(arch)))
            return table->name;
    }
    return NULL;
}

const char *anvil_cpu_model_name(anvil_cpu_model_t cpu)
{
    const cpu_model_info_t *info = find_cpu_model_info(cpu);
    return info ? info->name : "unknown";
}

anvil_cpu_features_t anvil_cpu_arch_feature_mask(anvil_arch_t arch)
{
    return cpu_features_in_modes(anvil_cpu_feature_table(arch), cpu_arch_bit(arch));
}

anvil_cpu_features_t anvil_cpu_mode_features(anvil_arch_t arch)
{
    anvil_cpu_features_t modes = 0;
    for (const anvil_cpu_feature_info_t *table = anvil_cpu_feature_table(arch); table && table->name; table++)
        if (table->mode && (table->archs & cpu_arch_bit(arch)))
            modes |= table->feature;
    return anvil_cpu_features_needed(arch, modes);
}

anvil_cpu_model_t anvil_arch_default_cpu(anvil_arch_t arch)
{
    switch (arch) {
        case ANVIL_ARCH_X86:     return ANVIL_CPU_X86_PENTIUM4;
        case ANVIL_ARCH_X86_64:  return ANVIL_CPU_X86_64_GENERIC;
        case ANVIL_ARCH_S370:    return ANVIL_CPU_S370_BASE;
        case ANVIL_ARCH_S370_XA: return ANVIL_CPU_S370_XA;
        case ANVIL_ARCH_S390:    return ANVIL_CPU_S390_G5;
        case ANVIL_ARCH_ZARCH:   return ANVIL_CPU_ZARCH_Z900;
        case ANVIL_ARCH_PPC32:   return ANVIL_CPU_PPC_G3;
        case ANVIL_ARCH_PPC64:   return ANVIL_CPU_PPC64_POWER4;
        case ANVIL_ARCH_PPC64LE: return ANVIL_CPU_PPC64_POWER8;
        case ANVIL_ARCH_ARM64:   return ANVIL_CPU_ARM64_GENERIC;
        case ANVIL_ARCH_M68K:    return ANVIL_CPU_M68K_68020;
        default:                 return ANVIL_CPU_GENERIC;
    }
}

anvil_cpu_features_t anvil_cpu_model_features(anvil_cpu_model_t cpu)
{
    const cpu_model_info_t *info = find_cpu_model_info(cpu);
    return info ? info->features : 0;
}

const anvil_sched_model_t *anvil_cpu_sched_model(anvil_cpu_model_t cpu)
{
    const cpu_model_info_t *info = find_cpu_model_info(cpu);
    return info ? info->sched : NULL;
}

anvil_sched_unit_t anvil_sched_class_unit(anvil_sched_class_t sched_class)
{
    switch (sched_class) {
    case ANVIL_SCHED_LOAD:
    case ANVIL_SCHED_STORE:
        return ANVIL_SCHED_UNIT_MEMORY;
    case ANVIL_SCHED_FP_ADD:
    case ANVIL_SCHED_FP_MUL:
    case ANVIL_SCHED_FP_DIV:
    case ANVIL_SCHED_VECTOR:
        return ANVIL_SCHED_UNIT_FP_VECTOR;
    case ANVIL_SCHED_BRANCH:
        return ANVIL_SCHED_UNIT_BRANCH;
    default:
        return ANVIL_SCHED_UNIT_INTEGER;
    }
}

unsigned anvil_ctx_loop_alignment(const anvil_ctx_t *ctx, unsigned *max_skip)
{
    if (max_skip)
        *max_skip = 0;
    if (!ctx)
        return 1;
    for (size_t i = 0; i < sizeof loop_alignment_table / sizeof loop_alignment_table[0]; i++) {
        if (loop_alignment_table[i].model == ctx->cpu_model) {
            if (max_skip)
                *max_skip = loop_alignment_table[i].max_skip;
            return loop_alignment_table[i].bytes;
        }
    }
    const cpu_model_info_t *info = find_cpu_model_info(ctx->cpu_model);
    /* The model's own architecture: a 64-bit core aligns 32-bit code as it does its own. */
    const anvil_arch_info_t *arch = anvil_arch_get_info(info && info->arch < ANVIL_ARCH_COUNT ? info->arch : ctx->arch);
    return arch && arch->loop_align ? arch->loop_align : 1;
}

anvil_cpu_loop_costs_t anvil_cpu_loop_costs(anvil_cpu_model_t cpu)
{
    const cpu_model_info_t *info = find_cpu_model_info(cpu);
    return info ? info->loop : find_cpu_model_info(ANVIL_CPU_GENERIC)->loop;
}

/* Opaque accessors so context.c can validate a candidate CPU without
 * re-exposing cpu_model_info_t across the codebase. */
const void *anvil_cpu_table_find(anvil_cpu_model_t model)
{
    return (const void *)find_cpu_model_info(model);
}

const char *anvil_cpu_table_info_name(const void *opaque)
{
    return opaque ? ((const cpu_model_info_t *)opaque)->name : NULL;
}

anvil_arch_t anvil_cpu_table_info_arch(const void *opaque)
{
    return opaque ? ((const cpu_model_info_t *)opaque)->arch : ANVIL_ARCH_COUNT;
}
