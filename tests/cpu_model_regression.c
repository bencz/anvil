/* The CPU catalogue: every model resolves by its name (and its aliases) on
 * the architectures it runs, every model's feature set is closed under the
 * features' dependencies and inside its family's mask, the sets of
 * representative models match clang's and GCC's, enabling a feature brings
 * what it builds on, disabling one removes what builds on it, every
 * feature has a name and a model lacking it. */
#include "anvil/anvil_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(bool condition, const char *what, const char *detail)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
        failures++;
    }
}

/* The architecture a model is defined for (ANVIL_ARCH_COUNT: none). */
static anvil_arch_t model_arch(anvil_cpu_model_t model)
{
    return anvil_cpu_table_info_arch(anvil_cpu_table_find(model));
}

static bool has(anvil_cpu_features_t features, anvil_cpu_features_t wanted)
{
    return (features & wanted) == wanted;
}

static anvil_cpu_features_t closed(const anvil_cpu_feature_info_t *table, anvil_cpu_features_t features)
{
    for (bool grew = true; grew;) {
        grew = false;
        for (const anvil_cpu_feature_info_t *entry = table; entry && entry->name; entry++) {
            if ((features & entry->feature) && !has(features, entry->needs)) {
                features |= entry->needs;
                grew = true;
            }
        }
    }
    return features;
}

/* Every model by its own name, closed, in its family's mask. */
static void test_models(void)
{
    for (int model = 1; model < 6000; model++) {
        const void *info = anvil_cpu_table_find((anvil_cpu_model_t)model);
        if (!info)
            continue;
        const char *name = anvil_cpu_model_name((anvil_cpu_model_t)model);
        anvil_arch_t arch = model_arch((anvil_cpu_model_t)model);
        for (int runs = 0; runs < ANVIL_ARCH_COUNT; runs++) {
            if (!anvil_cpu_arch_runs(arch, (anvil_arch_t)runs))
                continue;
            anvil_cpu_model_t found = ANVIL_CPU_GENERIC;
            check(anvil_cpu_model_lookup((anvil_arch_t)runs, name, &found) && found == (anvil_cpu_model_t)model, "model found by its name", name);
        }
        anvil_cpu_features_t features = anvil_cpu_model_features((anvil_cpu_model_t)model);
        check(closed(anvil_cpu_feature_table(arch), features) == features, "model lists every feature its features need", name);
        check((features & ~anvil_cpu_arch_feature_mask(arch)) == 0, "model's features are its family's", name);
    }
    anvil_cpu_model_t cpu = ANVIL_CPU_GENERIC;
    check(!anvil_cpu_model_lookup(ANVIL_ARCH_X86_64, "power9", &cpu), "another family's model is not found", "power9 on x86-64");
    check(!anvil_cpu_model_lookup(ANVIL_ARCH_X86_64, "no-such-cpu", &cpu), "an unknown name is not found", NULL);
}

static void test_aliases(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
        anvil_cpu_model_t model;
    } aliases[] = {
        { ANVIL_ARCH_X86_64, "icelake", ANVIL_CPU_X86_64_ICELAKE },
        { ANVIL_ARCH_X86_64, "icelake-client", ANVIL_CPU_X86_64_ICELAKE },
        { ANVIL_ARCH_X86_64, "znver1", ANVIL_CPU_X86_64_ZEN },
        { ANVIL_ARCH_X86_64, "znver4", ANVIL_CPU_X86_64_ZEN4 },
        { ANVIL_ARCH_X86, "znver5", ANVIL_CPU_X86_64_ZEN5 },
        { ANVIL_ARCH_PPC32, "750", ANVIL_CPU_PPC_G3 },
        { ANVIL_ARCH_PPC32, "7400", ANVIL_CPU_PPC_G4 },
        { ANVIL_ARCH_PPC32, "7450", ANVIL_CPU_PPC_G4E },
        { ANVIL_ARCH_PPC32, "603e", ANVIL_CPU_PPC_603 },
        { ANVIL_ARCH_PPC32, "604e", ANVIL_CPU_PPC_604 },
        { ANVIL_ARCH_ZARCH, "zEC12", ANVIL_CPU_ZARCH_ZEC12 },
        { ANVIL_ARCH_ZARCH, "zec12", ANVIL_CPU_ZARCH_ZEC12 },
        { ANVIL_ARCH_ZARCH, "arch5", ANVIL_CPU_ZARCH_Z900 },
        { ANVIL_ARCH_ZARCH, "arch11", ANVIL_CPU_ZARCH_Z13 },
        { ANVIL_ARCH_S390, "arch15", ANVIL_CPU_ZARCH_Z17 },
        { ANVIL_ARCH_ARM64, "armv8-a", ANVIL_CPU_ARM64_GENERIC },
    };
    for (size_t i = 0; i < sizeof aliases / sizeof aliases[0]; i++) {
        anvil_cpu_model_t found = ANVIL_CPU_GENERIC;
        check(anvil_cpu_model_lookup(aliases[i].arch, aliases[i].name, &found) && found == aliases[i].model, "alias", aliases[i].name);
    }
}

/* Representative sets, as clang 23 -march=X -E -dM and GCC 16 define them. */
static void test_x86_sets(void)
{
    const anvil_cpu_features_t avx512_v4 = ANVIL_FEATURE_X86_AVX512F | ANVIL_FEATURE_X86_AVX512CD | ANVIL_FEATURE_X86_AVX512BW |
                                           ANVIL_FEATURE_X86_AVX512DQ | ANVIL_FEATURE_X86_AVX512VL;
    anvil_cpu_features_t v3 = anvil_cpu_model_features(ANVIL_CPU_X86_64_V3);
    check(has(v3, ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_F16C | ANVIL_FEATURE_X86_BMI2 | ANVIL_FEATURE_X86_MOVBE |
                      ANVIL_FEATURE_X86_LZCNT | ANVIL_FEATURE_X86_CX16),
          "x86-64-v3", NULL);
    check(!(v3 & (ANVIL_FEATURE_X86_AES | ANVIL_FEATURE_X86_PCLMUL | ANVIL_FEATURE_X86_AVX512F)), "x86-64-v3 has no AES, PCLMUL or AVX-512", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_X86_64_V4) == (v3 | avx512_v4), "x86-64-v4 is v3 and AVX-512 F/CD/BW/DQ/VL", NULL);
    check(!(anvil_cpu_model_features(ANVIL_CPU_X86_64_HASWELL) & ANVIL_FEATURE_X86_AES), "haswell has no AES (clang, GCC)", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_X86_64_SKYLAKE), ANVIL_FEATURE_X86_AES | ANVIL_FEATURE_X86_ADX), "skylake", NULL);

    anvil_cpu_features_t rocket = anvil_cpu_model_features(ANVIL_CPU_X86_64_ROCKETLAKE);
    check(has(rocket, avx512_v4 | ANVIL_FEATURE_X86_AVX512VNNI | ANVIL_FEATURE_X86_AVX512IFMA | ANVIL_FEATURE_X86_AVX512VBMI |
                          ANVIL_FEATURE_X86_AVX512VBMI2 | ANVIL_FEATURE_X86_AVX512BITALG | ANVIL_FEATURE_X86_AVX512VPOPCNTDQ |
                          ANVIL_FEATURE_X86_GFNI | ANVIL_FEATURE_X86_VAES | ANVIL_FEATURE_X86_ADX),
          "rocketlake", NULL);
    check(!(rocket & (ANVIL_FEATURE_X86_AVX512BF16 | ANVIL_FEATURE_X86_AVX512FP16 | ANVIL_FEATURE_X86_AVXVNNI | ANVIL_FEATURE_X86_AVX10_1)),
          "rocketlake has no BF16, FP16, AVX-VNNI or AVX10", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_X86_64_ICELAKE_SERVER) == rocket, "icelake-server is the Ice Lake set", NULL);

    anvil_cpu_features_t spr = anvil_cpu_model_features(ANVIL_CPU_X86_64_SAPPHIRERAPIDS);
    check(has(spr, ANVIL_FEATURE_X86_AVX512FP16 | ANVIL_FEATURE_X86_AVX512BF16 | ANVIL_FEATURE_X86_AVXVNNI), "sapphirerapids", NULL);
    check(!(spr & (ANVIL_FEATURE_X86_AVX10_1 | ANVIL_FEATURE_X86_APX)), "sapphirerapids has no AVX10 or APX", NULL);
    anvil_cpu_features_t dmr = anvil_cpu_model_features(ANVIL_CPU_X86_64_DIAMONDRAPIDS);
    check(has(dmr, spr | ANVIL_FEATURE_X86_AVX10_2 | ANVIL_FEATURE_X86_APX | ANVIL_FEATURE_X86_CMPCCXADD | ANVIL_FEATURE_X86_AVXVNNIINT8),
          "diamondrapids", NULL);

    anvil_cpu_features_t arrow = anvil_cpu_model_features(ANVIL_CPU_X86_64_ARROWLAKE);
    check(has(arrow, ANVIL_FEATURE_X86_AVXVNNI | ANVIL_FEATURE_X86_AVXIFMA | ANVIL_FEATURE_X86_AVXVNNIINT8 | ANVIL_FEATURE_X86_CMPCCXADD),
          "arrowlake", NULL);
    check(!(arrow & ANVIL_FEATURE_X86_AVX512F), "arrowlake has no AVX-512", NULL);

    anvil_cpu_features_t zen4 = anvil_cpu_model_features(ANVIL_CPU_X86_64_ZEN4);
    check(has(zen4, avx512_v4 | ANVIL_FEATURE_X86_AVX512BF16 | ANVIL_FEATURE_X86_AVX512VNNI | ANVIL_FEATURE_X86_GFNI | ANVIL_FEATURE_X86_VAES |
                        ANVIL_FEATURE_X86_VPCLMULQDQ | ANVIL_FEATURE_X86_SHA | ANVIL_FEATURE_X86_ADX | ANVIL_FEATURE_X86_SSE4A),
          "zen4", NULL);
    check(!(zen4 & (ANVIL_FEATURE_X86_AVX512FP16 | ANVIL_FEATURE_X86_AVXVNNI)), "zen4 has no FP16 or AVX-VNNI", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_X86_64_ZEN5) == (zen4 | ANVIL_FEATURE_X86_AVXVNNI), "zen5 is zen4 and AVX-VNNI", NULL);
}

/* clang 23 --print-enabled-extensions for -mcpu=X / -march=X. */
static void test_arm64_sets(void)
{
    const anvil_cpu_features_t v9_core = ANVIL_FEATURE_ARM64_NEON | ANVIL_FEATURE_ARM64_ATOMICS | ANVIL_FEATURE_ARM64_LSE2 | ANVIL_FEATURE_ARM64_RCPC |
                                         ANVIL_FEATURE_ARM64_RCPC2 | ANVIL_FEATURE_ARM64_CRC32 | ANVIL_FEATURE_ARM64_DOTPROD | ANVIL_FEATURE_ARM64_I8MM |
                                         ANVIL_FEATURE_ARM64_BF16 | ANVIL_FEATURE_ARM64_FP16 | ANVIL_FEATURE_ARM64_FHM | ANVIL_FEATURE_ARM64_SVE |
                                         ANVIL_FEATURE_ARM64_SVE2 | ANVIL_FEATURE_ARM64_SVE_BITPERM | ANVIL_FEATURE_ARM64_FLAGM | ANVIL_FEATURE_ARM64_JSCVT |
                                         ANVIL_FEATURE_ARM64_FCMA | ANVIL_FEATURE_ARM64_FRINTTS | ANVIL_FEATURE_ARM64_PAUTH | ANVIL_FEATURE_ARM64_BTI |
                                         ANVIL_FEATURE_ARM64_RDM;
    static const anvil_cpu_model_t v9_cores[] = {
        ANVIL_CPU_ARM64_CORTEX_A510, ANVIL_CPU_ARM64_CORTEX_A520, ANVIL_CPU_ARM64_CORTEX_A710, ANVIL_CPU_ARM64_CORTEX_A715,
        ANVIL_CPU_ARM64_CORTEX_A720, ANVIL_CPU_ARM64_CORTEX_A725, ANVIL_CPU_ARM64_CORTEX_X2,   ANVIL_CPU_ARM64_CORTEX_X3,
        ANVIL_CPU_ARM64_CORTEX_X4,   ANVIL_CPU_ARM64_CORTEX_X925, ANVIL_CPU_ARM64_NEOVERSE_N2, ANVIL_CPU_ARM64_NEOVERSE_N3,
        ANVIL_CPU_ARM64_NEOVERSE_V2,
    };
    for (size_t i = 0; i < sizeof v9_cores / sizeof v9_cores[0]; i++)
        check(anvil_cpu_model_features(v9_cores[i]) == v9_core, "the Armv9.0 core set, no cryptography", anvil_cpu_model_name(v9_cores[i]));
    check(anvil_cpu_model_features(ANVIL_CPU_ARM64_NEOVERSE_V3) == (v9_core | ANVIL_FEATURE_ARM64_LS64), "neoverse-v3", NULL);
    check(!(anvil_cpu_model_features(ANVIL_CPU_ARM64_CORTEX_A76) & (ANVIL_FEATURE_ARM64_JSCVT | ANVIL_FEATURE_ARM64_FCMA)), "cortex-a76 is v8.2: no JSCVT/FCMA", NULL);
    anvil_cpu_features_t v1 = anvil_cpu_model_features(ANVIL_CPU_ARM64_NEOVERSE_V1);
    check(has(v1, ANVIL_FEATURE_ARM64_SVE | ANVIL_FEATURE_ARM64_JSCVT | ANVIL_FEATURE_ARM64_FCMA | ANVIL_FEATURE_ARM64_SHA3 | ANVIL_FEATURE_ARM64_SM4) &&
              !(v1 & ANVIL_FEATURE_ARM64_SVE2),
          "neoverse-v1", NULL);
    anvil_cpu_features_t m1 = anvil_cpu_model_features(ANVIL_CPU_ARM64_APPLE_M1);
    check(has(m1, ANVIL_FEATURE_ARM64_SHA3 | ANVIL_FEATURE_ARM64_FHM | ANVIL_FEATURE_ARM64_FRINTTS | ANVIL_FEATURE_ARM64_PAUTH | ANVIL_FEATURE_ARM64_LSE2) &&
              !(m1 & (ANVIL_FEATURE_ARM64_BTI | ANVIL_FEATURE_ARM64_I8MM | ANVIL_FEATURE_ARM64_BF16)),
          "apple-m1", NULL);
    anvil_cpu_features_t m2 = m1 | ANVIL_FEATURE_ARM64_I8MM | ANVIL_FEATURE_ARM64_BF16 | ANVIL_FEATURE_ARM64_BTI;
    check(anvil_cpu_model_features(ANVIL_CPU_ARM64_APPLE_M2) == m2 && anvil_cpu_model_features(ANVIL_CPU_ARM64_APPLE_M3) == m2, "apple-m2/m3", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_ARM64_APPLE_M4) == (m2 | ANVIL_FEATURE_ARM64_SME | ANVIL_FEATURE_ARM64_SME2), "apple-m4: SME2, no SVE", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_ARM64_AMPERE1) == m2, "ampere1", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_ARM64_AMPERE1B) == (m2 | ANVIL_FEATURE_ARM64_SM4 | ANVIL_FEATURE_ARM64_CSSC), "ampere1b", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_ARM64_ORYON1) == (m2 | ANVIL_FEATURE_ARM64_SM4), "oryon-1", NULL);
    anvil_cpu_features_t v8_1 = anvil_cpu_model_features(ANVIL_CPU_ARM64_V8_1A);
    check(v8_1 == (ANVIL_FEATURE_ARM64_NEON | ANVIL_FEATURE_ARM64_CRC32 | ANVIL_FEATURE_ARM64_ATOMICS | ANVIL_FEATURE_ARM64_RDM), "armv8.1-a", NULL);
    check(!(anvil_cpu_model_features(ANVIL_CPU_ARM64_V9_6A) & (ANVIL_FEATURE_ARM64_AES | ANVIL_FEATURE_ARM64_SHA256)), "levels carry no cryptography", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_ARM64_V9_4A), ANVIL_FEATURE_ARM64_SVE2P1 | ANVIL_FEATURE_ARM64_CSSC | ANVIL_FEATURE_ARM64_MOPS), "armv9.4-a", NULL);
}

/* clang 23 -mcpu=X -E -dM, GCC's rs6000-cpus.def and LLVM's PPC.td. */
static void test_ppc_sets(void)
{
    check(anvil_cpu_model_features(ANVIL_CPU_PPC_601) == 0, "601: no time base, no graphics group", NULL);
    anvil_cpu_features_t g4 = anvil_cpu_model_features(ANVIL_CPU_PPC_G4);
    check(g4 == (ANVIL_FEATURE_PPC_GFXOPT | ANVIL_FEATURE_PPC_MFTB | ANVIL_FEATURE_PPC_ALTIVEC) && anvil_cpu_model_features(ANVIL_CPU_PPC_G4E) == g4,
          "7400/7450: graphics group, time base, AltiVec, no fsqrt", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_PPC_440FP) == ANVIL_FEATURE_PPC_MFTB, "440fp: no fsqrt, no isel", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_PPC_476FP), ANVIL_FEATURE_PPC_MFOCRF | ANVIL_FEATURE_PPC_FPRND | ANVIL_FEATURE_PPC_CMPB), "476fp", NULL);
    anvil_cpu_features_t e6500 = anvil_cpu_model_features(ANVIL_CPU_PPC64_E6500);
    check(has(e6500, ANVIL_FEATURE_PPC_64BIT | ANVIL_FEATURE_PPC_ISEL | ANVIL_FEATURE_PPC_ALTIVEC) && !(e6500 & (ANVIL_FEATURE_PPC_VSX | ANVIL_FEATURE_PPC_FSQRT)),
          "e6500: AltiVec without VSX", NULL);
    anvil_cpu_features_t power6 = anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER6);
    check(has(power6, ANVIL_FEATURE_PPC_FCPSGN | ANVIL_FEATURE_PPC_LFIWAX | ANVIL_FEATURE_PPC_MFOCRF) && !(power6 & ANVIL_FEATURE_PPC_VSX), "power6", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER8),
              ANVIL_FEATURE_PPC_DIRECT_MOVE | ANVIL_FEATURE_PPC_PARTWORD_ATOMICS | ANVIL_FEATURE_PPC_HTM | ANVIL_FEATURE_PPC_ISA207),
          "power8", NULL);
    static const anvil_cpu_model_t isa207_models[] = { ANVIL_CPU_PPC64_POWER9, ANVIL_CPU_PPC64_POWER10, ANVIL_CPU_PPC64_POWER11 };
    for (size_t m = 0; m < sizeof(isa207_models) / sizeof(isa207_models[0]); m++)
        check(has(anvil_cpu_model_features(isa207_models[m]), ANVIL_FEATURE_PPC_ISA207), "POWER9 and later: ISA 2.07", NULL);
    check(!(anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER7) & ANVIL_FEATURE_PPC_ISA207), "power7: before ISA 2.07", NULL);
    anvil_ctx_t *isa_ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64LE, NULL);
    check(isa_ctx && anvil_ctx_set_cpu(isa_ctx, ANVIL_CPU_PPC64_POWER9) == ANVIL_OK && anvil_ctx_disable_feature(isa_ctx, ANVIL_FEATURE_PPC_ISA207) == ANVIL_OK &&
              !anvil_ctx_has_feature(isa_ctx, ANVIL_FEATURE_PPC_ISA300) && anvil_ctx_set_cpu(isa_ctx, ANVIL_CPU_PPC64_POWER7) == ANVIL_OK &&
              anvil_ctx_enable_feature(isa_ctx, ANVIL_FEATURE_PPC_ISA300) == ANVIL_OK && anvil_ctx_has_feature(isa_ctx, ANVIL_FEATURE_PPC_ISA207),
          "ISA 3.0 needs ISA 2.07", NULL);
    anvil_ctx_destroy(isa_ctx);
    check(has(anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER9), ANVIL_FEATURE_PPC_HTM), "power9 keeps transactional memory", NULL);
    anvil_cpu_features_t power10 = anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER10);
    check(has(power10, ANVIL_FEATURE_PPC_PREFIXED | ANVIL_FEATURE_PPC_PCREL | ANVIL_FEATURE_PPC_POWER10_VEC | ANVIL_FEATURE_PPC_MMA) &&
              !(power10 & ANVIL_FEATURE_PPC_HTM),
          "power10: prefixed instructions, no transactional memory", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_PPC64_POWER11) == power10, "power11 = power10", NULL);
}

/* The Principles of Operation's facilities per machine; LLVM agrees
 * where it models them (llvm-mc -mcpu=X accepts CELFBR from z196, CDZT
 * from zEC12, CDPT, LZRG and LOCHI from z13, VAP from z14, VSRPR from
 * z16, VCVBQ, VGEM and BDEPG from z17). */
static void test_zarch_sets(void)
{
    anvil_cpu_features_t g1 = anvil_cpu_model_features(ANVIL_CPU_S390_G1);
    check(has(g1, ANVIL_FEATURE_ZARCH_STRING | ANVIL_FEATURE_ZARCH_CMPMVE) && !(g1 & ANVIL_FEATURE_ZARCH_BFP), "ESA/390 G1: string and MVCLE, no BFP", NULL);
    check(!(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z900) & ANVIL_FEATURE_ZARCH_HFPM), "z900: no HFP multiply-add", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z990), ANVIL_FEATURE_ZARCH_HFPM | ANVIL_FEATURE_ZARCH_LONGDISP), "z990", NULL);
    anvil_cpu_features_t z10 = anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z10);
    check(has(z10, ANVIL_FEATURE_ZARCH_EXECUTE_EXT) && !(z10 & ANVIL_FEATURE_ZARCH_FPEXT), "z10: EXRL, no unsigned BFP conversions", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z196), ANVIL_FEATURE_ZARCH_FPEXT), "z196: unsigned BFP conversions", NULL);
    anvil_cpu_features_t zec12 = anvil_cpu_model_features(ANVIL_CPU_ZARCH_ZEC12);
    check(has(zec12, ANVIL_FEATURE_ZARCH_INTERLOCKED2 | ANVIL_FEATURE_ZARCH_DFP_ZONED) && !(zec12 & ANVIL_FEATURE_ZARCH_DFP_PACKED), "zEC12", NULL);
    anvil_cpu_features_t z13 = anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z13);
    check(has(z13, ANVIL_FEATURE_ZARCH_LOADSTORE2 | ANVIL_FEATURE_ZARCH_DFP_PACKED | ANVIL_FEATURE_ZARCH_LZRB) && !(z13 & ANVIL_FEATURE_ZARCH_VECTOR_PD),
          "z13: no vector packed decimal", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z14), ANVIL_FEATURE_ZARCH_VECTOR_PD), "z14", NULL);
    check(has(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z15), ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH), "z15", NULL);
    anvil_cpu_features_t z16 = anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z16);
    check(has(z16, ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH2 | ANVIL_FEATURE_ZARCH_NNPA) && !(z16 & ANVIL_FEATURE_ZARCH_VECTOR_ENH3), "z16", NULL);
    check(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z17) ==
              (z16 | ANVIL_FEATURE_ZARCH_VECTOR_ENH3 | ANVIL_FEATURE_ZARCH_MISCEXT4 | ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH3),
          "z17 = z16 + vector enhancements 3, miscellaneous extensions 4, packed decimal enhancement 3", NULL);
}

static anvil_ctx_t *context(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    check(ctx && anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK, "context", anvil_cpu_model_name(cpu));
    return ctx;
}

static void test_x86_overrides(void)
{
    anvil_ctx_t *ctx = context(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_X86_AVX512VL) == ANVIL_OK, "enable avx512vl", NULL);
    check(has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_X86_AVX512F | ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_F16C |
                                                   ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_SSE42 | ANVIL_FEATURE_X86_SSSE3),
          "AVX512VL brings AVX512F, AVX2, FMA, F16C and the SSE levels", NULL);
    check(!anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_AVX512BW), "AVX512VL brings no BW", NULL);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_X86_SSE41) == ANVIL_OK, "disable sse4.1", NULL);
    check(!(anvil_ctx_get_cpu_features(ctx) & (ANVIL_FEATURE_X86_SSE41 | ANVIL_FEATURE_X86_SSE42 | ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_AVX512VL)),
          "disabling SSE4.1 removes what builds on it, even an enabled feature", NULL);
    check(has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_X86_SSSE3), "disabling SSE4.1 keeps SSSE3", NULL);
    anvil_ctx_destroy(ctx);

    ctx = context(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_GENERIC);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_X86_AVX10_2) == ANVIL_OK, "enable avx10.2", NULL);
    check(has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_X86_AVX10_1 | ANVIL_FEATURE_X86_AVX512FP16 | ANVIL_FEATURE_X86_AVX512BF16 |
                                                   ANVIL_FEATURE_X86_AVX512VBMI2 | ANVIL_FEATURE_X86_AVX512VL),
          "AVX10.2 brings AVX10.1 and the Sapphire Rapids AVX-512 set", NULL);
    anvil_ctx_destroy(ctx);

    ctx = context(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SAPPHIRERAPIDS);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_X86_AVX) == ANVIL_OK, "disable avx", NULL);
    anvil_cpu_features_t left = anvil_ctx_get_cpu_features(ctx);
    check(!(left & (ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_FMA | ANVIL_FEATURE_X86_F16C | ANVIL_FEATURE_X86_AVX512F | ANVIL_FEATURE_X86_AVX512FP16 |
                    ANVIL_FEATURE_X86_VAES | ANVIL_FEATURE_X86_VPCLMULQDQ | ANVIL_FEATURE_X86_AVXVNNI)),
          "disabling AVX removes every AVX-based extension", NULL);
    check(has(left, ANVIL_FEATURE_X86_SSE42 | ANVIL_FEATURE_X86_AES | ANVIL_FEATURE_X86_PCLMUL | ANVIL_FEATURE_X86_GFNI | ANVIL_FEATURE_X86_SHA |
                        ANVIL_FEATURE_X86_BMI2 | ANVIL_FEATURE_X86_POPCNT),
          "disabling AVX keeps the SSE and scalar extensions", NULL);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_X86_AVX2) == ANVIL_OK && has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_X86_AVX),
          "enabling AVX2 again brings AVX back", NULL);
    check(anvil_ctx_enable_feature(ctx, 1ULL << 63) == ANVIL_ERR_INVALID_ARG, "an undefined bit is refused", NULL);
    anvil_ctx_destroy(ctx);

    /* CMPXCHG16B, APX and CMPccXADD exist in 64-bit mode only: i386 has
     * none of them, even on a 64-bit core that has them in 64-bit mode. */
    const anvil_cpu_features_t long_mode_only = ANVIL_FEATURE_X86_CX16 | ANVIL_FEATURE_X86_APX | ANVIL_FEATURE_X86_CMPCCXADD;
    anvil_cpu_features_t found = 0;
    check(!(anvil_cpu_arch_feature_mask(ANVIL_ARCH_X86) & long_mode_only), "i386's mask has no 64-bit-only feature", NULL);
    check(has(anvil_cpu_arch_feature_mask(ANVIL_ARCH_X86_64), long_mode_only), "x86-64's mask has them", NULL);
    check(anvil_cpu_arch_feature_mask(ANVIL_ARCH_NONE) == 0 && !anvil_cpu_feature_name(ANVIL_ARCH_NONE, ANVIL_FEATURE_X86_CX8),
          "no architecture has no feature", NULL);
    ctx = context(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_DIAMONDRAPIDS);
    check(!(anvil_ctx_get_cpu_features(ctx) & long_mode_only), "a 64-bit core keeps no 64-bit-only feature on i386", NULL);
    check(has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_X86_AVX10_2 | ANVIL_FEATURE_X86_CX8), "it keeps the others", NULL);
    for (anvil_cpu_features_t bits = long_mode_only; bits; bits &= bits - 1) {
        anvil_cpu_features_t bit = bits & -bits;
        const char *name = anvil_cpu_feature_name(ANVIL_ARCH_X86_64, bit);
        check(name && anvil_cpu_feature_lookup(ANVIL_ARCH_X86_64, name, &found) && found == bit, "a 64-bit-only feature is named in 64-bit mode", name);
        check(!anvil_cpu_feature_lookup(ANVIL_ARCH_X86, name, &found) && !anvil_cpu_feature_name(ANVIL_ARCH_X86, bit), "and not in i386", name);
        check(anvil_ctx_enable_feature(ctx, bit) == ANVIL_ERR_INVALID_ARG && !anvil_ctx_has_feature(ctx, bit), "i386 refuses a 64-bit-only feature", name);
    }
    anvil_cpu_features_t before = anvil_ctx_get_cpu_features(ctx);
    check(anvil_ctx_set_cpu_by_name(ctx, "haswell+apxf") != ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_64_DIAMONDRAPIDS &&
              anvil_ctx_get_cpu_features(ctx) == before,
          "i386 refuses apxf by name and keeps its CPU", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "haswell+avx512f") == ANVIL_OK && anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_AVX512F) &&
              !(anvil_ctx_get_cpu_features(ctx) & long_mode_only),
          "i386 takes the other features by name", NULL);
    anvil_ctx_destroy(ctx);
}

/* Every feature has a unique name that finds it, and a model of its
 * family lacks it (a gate that is never closed is never tested). */
static void test_feature_names(void)
{
    static const anvil_arch_t families[] = { ANVIL_ARCH_X86_64, ANVIL_ARCH_PPC64, ANVIL_ARCH_ZARCH, ANVIL_ARCH_ARM64 };
    for (size_t f = 0; f < sizeof families / sizeof families[0]; f++) {
        anvil_arch_t arch = families[f];
        anvil_cpu_features_t seen = 0;
        anvil_cpu_features_t present_everywhere = ~0ULL;
        for (int model = 1; model < 6000; model++) {
            if (anvil_cpu_table_find((anvil_cpu_model_t)model) && anvil_cpu_feature_table(model_arch((anvil_cpu_model_t)model)) == anvil_cpu_feature_table(arch))
                present_everywhere &= anvil_cpu_model_features((anvil_cpu_model_t)model);
        }
        for (const anvil_cpu_feature_info_t *entry = anvil_cpu_feature_table(arch); entry && entry->name; entry++) {
            anvil_cpu_features_t found = 0;
            check(entry->feature && !(entry->feature & (entry->feature - 1)), "a feature is one bit", entry->name);
            check(!(seen & entry->feature), "a feature is listed once", entry->name);
            seen |= entry->feature;
            check(anvil_cpu_feature_lookup(arch, entry->name, &found) && found == entry->feature, "feature found by its name", entry->name);
            check(anvil_cpu_feature_name(arch, entry->feature) == entry->name, "feature's name", entry->name);
            /* A feature every model has is the family's baseline: its default model has it. */
            check(!(present_everywhere & entry->feature) || (anvil_cpu_model_features(anvil_arch_default_cpu(arch)) & entry->feature),
                  "some model lacks the feature", entry->name);
        }
        check(seen == anvil_cpu_arch_feature_mask(arch), "the family's mask is its features", anvil_arch_get_info(arch)->name);
    }
    /* What a mode has needs nothing the mode lacks: enabling a feature never
     * yields a set the mode then drops. */
    for (int arch = 0; arch < ANVIL_ARCH_COUNT; arch++) {
        anvil_cpu_features_t mask = anvil_cpu_arch_feature_mask((anvil_arch_t)arch);
        check(!(anvil_cpu_features_needed((anvil_arch_t)arch, mask) & ~mask), "a mode's features need only its features",
              anvil_arch_get_info((anvil_arch_t)arch)->name);
    }
    anvil_cpu_features_t feature = 0;
    check(!anvil_cpu_feature_lookup(ANVIL_ARCH_X86_64, "altivec", &feature), "another family's feature is not found", NULL);
    check(anvil_cpu_feature_lookup(ANVIL_ARCH_X86, "avx512vl", &feature) && feature == ANVIL_FEATURE_X86_AVX512VL, "i386 shares the x86 names", NULL);
}

static void test_cpu_by_name(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "haswell+avx512vl+noavx2") == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_64_HASWELL,
          "model with features", NULL);
    anvil_cpu_features_t features = anvil_ctx_get_cpu_features(ctx);
    check(has(features, ANVIL_FEATURE_X86_AVX | ANVIL_FEATURE_X86_FMA) && !(features & (ANVIL_FEATURE_X86_AVX2 | ANVIL_FEATURE_X86_AVX512F)),
          "features apply in order: +noavx2 after +avx512vl removes both", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "+sse4a") == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_64_HASWELL &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_SSE4A) && !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_AVX2),
          "features alone keep the model and the earlier changes", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "haswell") == ANVIL_OK && anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_AVX2) &&
              !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_SSE4A),
          "a named model starts from its own set", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "znver4+nosuch") == ANVIL_ERR_INVALID_ARG && strstr(anvil_ctx_get_error(ctx), "nosuch") &&
              anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_64_HASWELL,
          "an unknown feature changes nothing", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "power9") == ANVIL_ERR_INVALID_ARG && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_64_HASWELL,
          "another family's model is refused", NULL);
    anvil_ctx_destroy(ctx);

    /* A model name that holds a '+'. */
    ctx = anvil_ctx_create_for_target(ANVIL_ARCH_PPC64, NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "power5+") == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_PPC64_POWER5P, "power5+", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "power4++altivec") == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_PPC64_POWER4P &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_ALTIVEC),
          "power4+ with a feature", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "power5+altivec") == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_PPC64_POWER5 &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_ALTIVEC),
          "power5 with a feature", NULL);
    check(anvil_ctx_set_cpu_by_name(ctx, "power3+altivec") == ANVIL_ERR_INVALID_ARG && strstr(anvil_ctx_get_error(ctx), "'power3'") &&
              anvil_ctx_get_cpu(ctx) == ANVIL_CPU_PPC64_POWER5,
          "an unknown model is named", NULL);
    anvil_ctx_destroy(ctx);
}

/* The platform's default model: Apple's ARM64 machines start at the M1, i386 at the Pentium 4. */
static void test_default_cpu_per_abi(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    check(anvil_ctx_get_cpu(ctx) == ANVIL_CPU_ARM64_GENERIC, "Linux ARM64 starts at the generic ARMv8-A", NULL);
    check(anvil_ctx_set_abi(ctx, ANVIL_ABI_DARWIN) == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_ARM64_APPLE_M1 &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_ARM64_ATOMICS),
          "Darwin ARM64 defaults to the M1", NULL);
    check(anvil_ctx_set_cpu(ctx, ANVIL_CPU_GENERIC) == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_ARM64_APPLE_M1, "generic on Darwin is the M1", NULL);
    check(anvil_ctx_set_abi(ctx, ANVIL_ABI_SYSV) == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_ARM64_GENERIC, "back to Linux, back to ARMv8-A", NULL);
    check(anvil_ctx_set_cpu(ctx, ANVIL_CPU_ARM64_CORTEX_A53) == ANVIL_OK && anvil_ctx_set_abi(ctx, ANVIL_ABI_DARWIN) == ANVIL_OK &&
              anvil_ctx_get_cpu(ctx) == ANVIL_CPU_ARM64_CORTEX_A53,
          "a chosen model stays when the ABI changes", NULL);
    anvil_ctx_destroy(ctx);
    /* As clang -m32: SSE2 floating point. */
    ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    check(anvil_arch_default_cpu(ANVIL_ARCH_X86) == ANVIL_CPU_X86_PENTIUM4 && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_PENTIUM4 &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_SSE2),
          "i386 defaults to the Pentium 4", NULL);
    check(anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_I486) == ANVIL_OK && !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_X86_SSE2) &&
              anvil_ctx_set_cpu(ctx, ANVIL_CPU_GENERIC) == ANVIL_OK && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_X86_PENTIUM4,
          "generic on i386 is the Pentium 4", NULL);
    anvil_ctx_destroy(ctx);
}

static void test_arm64_overrides(void)
{
    anvil_ctx_t *ctx = context(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_GENERIC);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_ARM64_SVE2P1) == ANVIL_OK &&
              has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_ARM64_SVE2 | ANVIL_FEATURE_ARM64_SVE | ANVIL_FEATURE_ARM64_FP16),
          "SVE2.1 brings SVE2, SVE and FP16", NULL);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_ARM64_RCPC3) == ANVIL_OK &&
              has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_ARM64_RCPC2 | ANVIL_FEATURE_ARM64_RCPC),
          "RCPC3 brings RCPC2 and RCPC, a feature no model carries", NULL);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_ARM64_SVE) == ANVIL_OK &&
              !(anvil_ctx_get_cpu_features(ctx) & (ANVIL_FEATURE_ARM64_SVE2 | ANVIL_FEATURE_ARM64_SVE2P1)),
          "disabling SVE removes SVE2 and SVE2.1", NULL);
    anvil_ctx_destroy(ctx);
    ctx = context(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_APPLE_M4);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_ARM64_SME) == ANVIL_OK && !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_ARM64_SME2) &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_ARM64_BF16),
          "disabling SME removes SME2, keeps BF16", NULL);
    anvil_ctx_destroy(ctx);
}

/* The module announces to the assembler each extension the printer emits
 * instructions of and the CPU has, and no other: a model with every
 * extension announces nothing the printer does not use. */
static void test_arm64_directives(void)
{
    static const struct {
        anvil_abi_t abi;
        anvil_cpu_model_t model;
    } cases[] = {
        { ANVIL_ABI_SYSV, ANVIL_CPU_ARM64_GENERIC },
        { ANVIL_ABI_SYSV, ANVIL_CPU_ARM64_NEOVERSE_N1 },
        { ANVIL_ABI_SYSV, ANVIL_CPU_ARM64_NEOVERSE_V2 },
        { ANVIL_ABI_SYSV, ANVIL_CPU_ARM64_APPLE_M4 },
        { ANVIL_ABI_DARWIN, ANVIL_CPU_GENERIC },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
        check(ctx && anvil_ctx_set_abi(ctx, cases[i].abi) == ANVIL_OK && anvil_ctx_set_cpu(ctx, cases[i].model) == ANVIL_OK, "context",
              anvil_cpu_model_name(cases[i].model));
        anvil_module_t *mod = anvil_module_create(ctx, "m");
        anvil_type_t *type = anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false);
        anvil_func_t *func = anvil_func_create(mod, "f", type, ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_ret_void(ctx);
        char *text = NULL;
        size_t len = 0;
        const char *name = anvil_cpu_model_name(anvil_ctx_get_cpu(ctx));
        check(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "codegen", name);
        size_t announced = 0;
        for (const char *at = text; at && (at = strstr(at, "\t.arch_extension ")); at++)
            announced++;
        size_t expected = 0;
        for (const anvil_cpu_feature_info_t *feature = anvil_cpu_feature_table(ANVIL_ARCH_ARM64); text && feature->name; feature++) {
            if (!feature->assembler_extension)
                continue;
            char line[64];
            snprintf(line, sizeof line, "\t.arch_extension %s\n", feature->assembler_extension);
            bool wanted = feature->printed && anvil_ctx_has_feature(ctx, feature->feature);
            expected += wanted;
            check(!strstr(text, line) == !wanted, "an extension is announced exactly when printed and present", feature->name);
        }
        check(announced == expected, "no other extension is announced", name);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* PowerPC: the dependencies, the direct-move reader (a GPR splats into a
 * vector register with mtvsrd) and the multiply tuning, which follows the
 * core, not its vector facility. */
static void test_ppc_overrides(void)
{
    anvil_ctx_t *ctx = context(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_PPC_PCREL) == ANVIL_OK && anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_PREFIXED),
          "pc-relative addressing brings prefixed instructions", NULL);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_VSX) == ANVIL_OK &&
              !(anvil_ctx_get_cpu_features(ctx) & (ANVIL_FEATURE_PPC_DIRECT_MOVE | ANVIL_FEATURE_PPC_POWER8_VEC | ANVIL_FEATURE_PPC_POWER9_VEC)) &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_ALTIVEC),
          "disabling VSX removes direct moves and the POWER8/9 vector facilities, keeps AltiVec", NULL);
    anvil_ctx_destroy(ctx);

    ctx = context(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8);
    anvil_type_t *words = anvil_type_vector(ctx, anvil_type_i32(ctx), 4);
    check(anvil_vector_operation_cost(ctx, ANVIL_OP_SPLAT, words) != 0, "power8 splats a GPR", NULL);
    check(anvil_vector_operation_cost(ctx, ANVIL_OP_REDUCE_ADD, words) != 0, "power8 reduces into a GPR", NULL);
    check(anvil_ctx_shift_subtract_multiplies(ctx), "power8 multiplies by shifts and subtractions", NULL);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_DIRECT_MOVE) == ANVIL_OK, "disable direct moves", NULL);
    check(anvil_vector_operation_cost(ctx, ANVIL_OP_SPLAT, words) == 0, "no GPR splat without direct moves", NULL);
    check(anvil_vector_operation_cost(ctx, ANVIL_OP_REDUCE_ADD, words) == 0, "no reduction into a GPR without direct moves", NULL);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_POWER8_VEC) == ANVIL_OK && anvil_ctx_shift_subtract_multiplies(ctx),
          "the multiply tuning is the core's", NULL);
    anvil_ctx_destroy(ctx);

    /* Doubleword general registers exist in the 64-bit modes only: 32-bit
     * code on a POWER8 keeps their low words, so it reduces lanes into no
     * GPR and has no doubleword product or rotate; vector lanes stay. */
    anvil_cpu_features_t found = 0;
    check(!(anvil_cpu_arch_feature_mask(ANVIL_ARCH_PPC32) & ANVIL_FEATURE_PPC_64BIT_MODE) &&
              has(anvil_cpu_arch_feature_mask(ANVIL_ARCH_PPC64) & anvil_cpu_arch_feature_mask(ANVIL_ARCH_PPC64LE), ANVIL_FEATURE_PPC_64BIT_MODE),
          "64-bit mode is a feature of the 64-bit modes only", NULL);
    check(!anvil_cpu_feature_lookup(ANVIL_ARCH_PPC32, "64bit-mode", &found) && anvil_cpu_feature_lookup(ANVIL_ARCH_PPC64, "64bit-mode", &found) &&
              found == ANVIL_FEATURE_PPC_64BIT_MODE,
          "it is named in 64-bit mode only", NULL);
    static const anvil_arch_t ppc_modes[] = { ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE };
    for (size_t i = 0; i < sizeof ppc_modes / sizeof ppc_modes[0]; i++) {
        bool wide = ppc_modes[i] != ANVIL_ARCH_PPC32;
        const char *mode = anvil_arch_get_info(ppc_modes[i])->name;
        ctx = context(ppc_modes[i], ANVIL_CPU_PPC64_POWER8);
        words = anvil_type_vector(ctx, anvil_type_i32(ctx), 4);
        anvil_type_t *doublewords = anvil_type_vector(ctx, anvil_type_i64(ctx), 2);
        check(anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_64BIT_MODE) == wide && anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_64BIT) &&
                  anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_DIRECT_MOVE),
              "power8 keeps its 64-bit implementation and direct moves in every mode", mode);
        check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_PPC_64BIT_MODE) == (wide ? ANVIL_OK : ANVIL_ERR_INVALID_ARG),
              "32-bit mode refuses 64-bit mode", mode);
        if (wide) {
            check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_64BIT_MODE) == ANVIL_ERR_INVALID_ARG &&
                      anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_PPC_64BIT) == ANVIL_ERR_INVALID_ARG &&
                      anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_64BIT_MODE) && anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_64BIT),
                  "64-bit mode and the 64-bit implementation it needs are never disabled in 64-bit mode", mode);
            /* Refused before any part applies: the model and AltiVec stay. */
            check(anvil_ctx_set_cpu_by_name(ctx, "power7+noaltivec+no64bit") == ANVIL_ERR_INVALID_ARG &&
                      anvil_ctx_get_cpu(ctx) == ANVIL_CPU_PPC64_POWER8 && anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_ALTIVEC) &&
                      anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_64BIT_MODE),
                  "a part disabling the mode fails the whole name", mode);
        } else {
            check(anvil_ctx_set_cpu_by_name(ctx, "power8+no64bit") == ANVIL_OK && !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_PPC_64BIT) &&
                      anvil_ctx_set_cpu_by_name(ctx, "power8") == ANVIL_OK,
                  "32-bit mode may drop the 64-bit implementation", mode);
        }
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_REDUCE_ADD, words) != 0) == wide, "a reduction into a GPR needs 64-bit mode", mode);
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_SPLAT, doublewords) != 0) == wide, "a doubleword splat needs 64-bit mode", mode);
        check(anvil_vector_operation_cost(ctx, ANVIL_OP_ADD, words) != 0, "lane arithmetic needs no 64-bit mode", mode);
        check(anvil_vector_shape_cost(ctx, ANVIL_OP_FPTOUI, words, ANVIL_VECTOR_SHAPE_NARROW) != 0, "a narrowing conversion needs no 64-bit mode", mode);
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_REDUCE_OR, words) != 0) == wide, "a lane-mask test needs 64-bit mode", mode);
        check((anvil_vector_operation_cost(ctx, ANVIL_OP_REDUCE_MUL, words) != 0) == wide, "a lane product needs 64-bit mode", mode);
        anvil_ctx_destroy(ctx);
    }

    static const anvil_cpu_model_t mulli_cores[] = { ANVIL_CPU_PPC64_970, ANVIL_CPU_PPC64_POWER7, ANVIL_CPU_PPC64_E6500 };
    for (size_t i = 0; i < sizeof mulli_cores / sizeof mulli_cores[0]; i++) {
        ctx = context(ANVIL_ARCH_PPC64, mulli_cores[i]);
        check(!anvil_ctx_shift_subtract_multiplies(ctx), "an earlier core keeps mulli", anvil_cpu_model_name(mulli_cores[i]));
        anvil_ctx_destroy(ctx);
    }
}

static void test_zarch_overrides(void)
{
    anvil_ctx_t *ctx = context(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13);
    check(anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH3) == ANVIL_OK &&
              has(anvil_ctx_get_cpu_features(ctx), ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH2 | ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH | ANVIL_FEATURE_ZARCH_VECTOR_PD),
          "packed decimal enhancement 3 brings the earlier ones", NULL);
    anvil_ctx_destroy(ctx);
    ctx = context(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z17);
    check(anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_ZARCH_VECTOR) == ANVIL_OK &&
              !(anvil_ctx_get_cpu_features(ctx) & (ANVIL_FEATURE_ZARCH_VECTOR_ENH1 | ANVIL_FEATURE_ZARCH_VECTOR_ENH3 | ANVIL_FEATURE_ZARCH_VECTOR_PD |
                                                    ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH3)) &&
              anvil_ctx_has_feature(ctx, ANVIL_FEATURE_ZARCH_MISCEXT4),
          "disabling the vector facility removes what builds on it", NULL);
    anvil_ctx_destroy(ctx);
    ctx = context(ANVIL_ARCH_S390, ANVIL_CPU_ZARCH_Z17);
    check(anvil_ctx_get_cpu(ctx) == ANVIL_CPU_ZARCH_Z17, "a z/Architecture model on ESA/390 (AMODE 31)", NULL);
    anvil_ctx_destroy(ctx);
    static const anvil_arch_t s370_archs[] = { ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA };
    for (size_t i = 0; i < sizeof s370_archs / sizeof s370_archs[0]; i++) {
        ctx = anvil_ctx_create_for_target(s370_archs[i], NULL);
        check(ctx && anvil_cpu_arch_feature_mask(s370_archs[i]) == 0 && anvil_ctx_enable_feature(ctx, ANVIL_FEATURE_ZARCH_IMMREL) != ANVIL_OK &&
                  !anvil_ctx_has_feature(ctx, ANVIL_FEATURE_ZARCH_IMMREL),
              "S/370 takes none of the ESA/390 and later facilities", NULL);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    test_models();
    test_aliases();
    test_x86_sets();
    test_arm64_sets();
    test_ppc_sets();
    test_zarch_sets();
    test_x86_overrides();
    test_arm64_overrides();
    test_arm64_directives();
    test_ppc_overrides();
    test_zarch_overrides();
    test_feature_names();
    test_cpu_by_name();
    test_default_cpu_per_abi();
    if (failures)
        return 1;
    printf("cpu model regression tests passed\n");
    return 0;
}
