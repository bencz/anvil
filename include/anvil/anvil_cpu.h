/*
 * ANVIL - CPU Model System
 * 
 * This header defines CPU models, feature flags, and related types
 * for target-specific code generation and optimization.
 */

#ifndef ANVIL_CPU_H
#define ANVIL_CPU_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * CPU Model Enumeration
 * ============================================================================
 * Each architecture has specific CPU models with different instruction sets.
 * Setting a CPU model enables/disables specific features and optimizations.
 */

typedef enum {
    /* Generic/baseline for each architecture */
    ANVIL_CPU_GENERIC = 0,
    
    /* PowerPC 32-bit models (600-999 range) */
    ANVIL_CPU_PPC_G3 = 600,          /* PowerPC 750 (G3) */
    ANVIL_CPU_PPC_G4,                /* PowerPC 7400/7410 (G4) */
    ANVIL_CPU_PPC_G4E,               /* PowerPC 7450/7455/7447/7448 (G4e) */
    ANVIL_CPU_PPC_601,               /* PowerPC 601 */
    ANVIL_CPU_PPC_603,               /* PowerPC 603/603e */
    ANVIL_CPU_PPC_604,               /* PowerPC 604/604e */
    ANVIL_CPU_PPC_E500MC,            /* Freescale e500mc (Book E, classic FPU) */
    ANVIL_CPU_PPC_440FP,             /* IBM PowerPC 440 with its FPU */
    ANVIL_CPU_PPC_476FP,             /* IBM PowerPC 476 with its FPU */
    
    /* PowerPC 64-bit models (1000-1499 range) */
    ANVIL_CPU_PPC64_970 = 1000,      /* PowerPC 970 (G5) */
    ANVIL_CPU_PPC64_970FX,           /* PowerPC 970FX */
    ANVIL_CPU_PPC64_970MP,           /* PowerPC 970MP */
    ANVIL_CPU_PPC64_POWER4,          /* IBM POWER4 */
    ANVIL_CPU_PPC64_POWER4P,         /* IBM POWER4+ */
    ANVIL_CPU_PPC64_POWER5,          /* IBM POWER5 */
    ANVIL_CPU_PPC64_POWER5P,         /* IBM POWER5+ */
    ANVIL_CPU_PPC64_POWER6,          /* IBM POWER6 */
    ANVIL_CPU_PPC64_POWER7,          /* IBM POWER7 */
    ANVIL_CPU_PPC64_POWER8,          /* IBM POWER8 */
    ANVIL_CPU_PPC64_POWER9,          /* IBM POWER9 */
    ANVIL_CPU_PPC64_POWER10,         /* IBM POWER10 */
    ANVIL_CPU_PPC64_POWER11,         /* IBM Power11 */
    ANVIL_CPU_PPC64_E5500,           /* Freescale e5500 */
    ANVIL_CPU_PPC64_E6500,           /* Freescale e6500 (AltiVec) */
    
    /* IBM Mainframe models (2000-2499 range) */
    ANVIL_CPU_S370_BASE = 2000,      /* S/370 base */
    ANVIL_CPU_S370_XA,               /* S/370-XA */
    ANVIL_CPU_S390_G1,               /* S/390 G1 (9672-R11) */
    ANVIL_CPU_S390_G2,               /* S/390 G2 (9672-R21) */
    ANVIL_CPU_S390_G3,               /* S/390 G3 (9672-R31) */
    ANVIL_CPU_S390_G4,               /* S/390 G4 (9672-R41) */
    ANVIL_CPU_S390_G5,               /* S/390 G5 (9672-R51) */
    ANVIL_CPU_S390_G6,               /* S/390 G6 (9672-R61) */
    ANVIL_CPU_ZARCH_Z900,            /* z900 (z/Architecture) */
    ANVIL_CPU_ZARCH_Z990,            /* z990 */
    ANVIL_CPU_ZARCH_Z9,              /* z9 EC/BC */
    ANVIL_CPU_ZARCH_Z10,             /* z10 EC/BC */
    ANVIL_CPU_ZARCH_Z196,            /* z196 */
    ANVIL_CPU_ZARCH_ZEC12,           /* zEC12 */
    ANVIL_CPU_ZARCH_Z13,             /* z13 */
    ANVIL_CPU_ZARCH_Z14,             /* z14 */
    ANVIL_CPU_ZARCH_Z15,             /* z15 */
    ANVIL_CPU_ZARCH_Z16,             /* z16 */
    ANVIL_CPU_ZARCH_Z17,             /* z17 (arch15) */
    
    /* ARM64 models (3000-3499 range) */
    ANVIL_CPU_ARM64_GENERIC = 3000,  /* Generic ARMv8-A */
    ANVIL_CPU_ARM64_CORTEX_A53,      /* Cortex-A53 */
    ANVIL_CPU_ARM64_CORTEX_A55,      /* Cortex-A55 */
    ANVIL_CPU_ARM64_CORTEX_A57,      /* Cortex-A57 */
    ANVIL_CPU_ARM64_CORTEX_A72,      /* Cortex-A72 */
    ANVIL_CPU_ARM64_CORTEX_A73,      /* Cortex-A73 */
    ANVIL_CPU_ARM64_CORTEX_A75,      /* Cortex-A75 */
    ANVIL_CPU_ARM64_CORTEX_A76,      /* Cortex-A76 */
    ANVIL_CPU_ARM64_CORTEX_A77,      /* Cortex-A77 */
    ANVIL_CPU_ARM64_CORTEX_A78,      /* Cortex-A78 */
    ANVIL_CPU_ARM64_CORTEX_X1,       /* Cortex-X1 */
    ANVIL_CPU_ARM64_CORTEX_X2,       /* Cortex-X2 */
    ANVIL_CPU_ARM64_NEOVERSE_N1,     /* Neoverse N1 */
    ANVIL_CPU_ARM64_NEOVERSE_V1,     /* Neoverse V1 */
    ANVIL_CPU_ARM64_APPLE_M1,        /* Apple M1 */
    ANVIL_CPU_ARM64_APPLE_M2,        /* Apple M2 */
    ANVIL_CPU_ARM64_APPLE_M3,        /* Apple M3 */
    ANVIL_CPU_ARM64_APPLE_M4,        /* Apple M4 */
    ANVIL_CPU_ARM64_CORTEX_A510,     /* Cortex-A510 */
    ANVIL_CPU_ARM64_CORTEX_A520,     /* Cortex-A520 */
    ANVIL_CPU_ARM64_CORTEX_A710,     /* Cortex-A710 */
    ANVIL_CPU_ARM64_CORTEX_A715,     /* Cortex-A715 */
    ANVIL_CPU_ARM64_CORTEX_A720,     /* Cortex-A720 */
    ANVIL_CPU_ARM64_CORTEX_A725,     /* Cortex-A725 */
    ANVIL_CPU_ARM64_CORTEX_X3,       /* Cortex-X3 */
    ANVIL_CPU_ARM64_CORTEX_X4,       /* Cortex-X4 */
    ANVIL_CPU_ARM64_CORTEX_X925,     /* Cortex-X925 */
    ANVIL_CPU_ARM64_NEOVERSE_N2,     /* Neoverse N2 */
    ANVIL_CPU_ARM64_NEOVERSE_N3,     /* Neoverse N3 */
    ANVIL_CPU_ARM64_NEOVERSE_V2,     /* Neoverse V2 */
    ANVIL_CPU_ARM64_NEOVERSE_V3,     /* Neoverse V3 */
    ANVIL_CPU_ARM64_AMPERE1,         /* AmpereOne */
    ANVIL_CPU_ARM64_AMPERE1A,        /* AmpereOne A */
    ANVIL_CPU_ARM64_AMPERE1B,        /* AmpereOne B */
    ANVIL_CPU_ARM64_ORYON1,          /* Qualcomm Oryon */
    ANVIL_CPU_ARM64_V8_1A,           /* Armv8.1-A level (LLVM's defaults, no cryptography) */
    ANVIL_CPU_ARM64_V8_2A,           /* Armv8.2-A level */
    ANVIL_CPU_ARM64_V8_3A,           /* Armv8.3-A level */
    ANVIL_CPU_ARM64_V8_4A,           /* Armv8.4-A level */
    ANVIL_CPU_ARM64_V8_5A,           /* Armv8.5-A level */
    ANVIL_CPU_ARM64_V8_6A,           /* Armv8.6-A level */
    ANVIL_CPU_ARM64_V8_7A,           /* Armv8.7-A level */
    ANVIL_CPU_ARM64_V8_8A,           /* Armv8.8-A level */
    ANVIL_CPU_ARM64_V8_9A,           /* Armv8.9-A level */
    ANVIL_CPU_ARM64_V9A,             /* Armv9-A level */
    ANVIL_CPU_ARM64_V9_1A,           /* Armv9.1-A level */
    ANVIL_CPU_ARM64_V9_2A,           /* Armv9.2-A level */
    ANVIL_CPU_ARM64_V9_3A,           /* Armv9.3-A level */
    ANVIL_CPU_ARM64_V9_4A,           /* Armv9.4-A level */
    ANVIL_CPU_ARM64_V9_5A,           /* Armv9.5-A level */
    ANVIL_CPU_ARM64_V9_6A,           /* Armv9.6-A level */
    
    /* x86 models (4000-4499 range) */
    ANVIL_CPU_X86_I386 = 4000,       /* Intel 386 */
    ANVIL_CPU_X86_I486,              /* Intel 486 */
    ANVIL_CPU_X86_PENTIUM,           /* Intel Pentium */
    ANVIL_CPU_X86_PENTIUM_MMX,       /* Pentium MMX */
    ANVIL_CPU_X86_PENTIUM_PRO,       /* Pentium Pro */
    ANVIL_CPU_X86_PENTIUM2,          /* Pentium II */
    ANVIL_CPU_X86_PENTIUM3,          /* Pentium III */
    ANVIL_CPU_X86_PENTIUM4,          /* Pentium 4 */
    ANVIL_CPU_X86_K6,                /* AMD K6 */
    ANVIL_CPU_X86_ATHLON,            /* AMD Athlon */
    ANVIL_CPU_X86_ATHLON_XP,         /* AMD Athlon XP (K7 with SSE) */
    
    /* x86-64 models (4500-4999 range) */
    ANVIL_CPU_X86_64_GENERIC = 4500, /* Generic x86-64 */
    ANVIL_CPU_X86_64_NOCONA,         /* Intel Nocona */
    ANVIL_CPU_X86_64_CORE2,          /* Intel Core 2 */
    ANVIL_CPU_X86_64_NEHALEM,        /* Intel Nehalem */
    ANVIL_CPU_X86_64_WESTMERE,       /* Intel Westmere */
    ANVIL_CPU_X86_64_SANDYBRIDGE,    /* Intel Sandy Bridge */
    ANVIL_CPU_X86_64_IVYBRIDGE,      /* Intel Ivy Bridge */
    ANVIL_CPU_X86_64_HASWELL,        /* Intel Haswell */
    ANVIL_CPU_X86_64_BROADWELL,      /* Intel Broadwell */
    ANVIL_CPU_X86_64_SKYLAKE,        /* Intel Skylake */
    ANVIL_CPU_X86_64_ICELAKE,        /* Intel Ice Lake (client) */
    ANVIL_CPU_X86_64_ALDERLAKE,      /* Intel Alder Lake */
    ANVIL_CPU_X86_64_K8,             /* AMD K8 (Opteron/Athlon64) */
    ANVIL_CPU_X86_64_K10,            /* AMD K10 (Barcelona) */
    ANVIL_CPU_X86_64_BULLDOZER,      /* AMD Bulldozer */
    ANVIL_CPU_X86_64_ZEN,            /* AMD Zen */
    ANVIL_CPU_X86_64_ZEN2,           /* AMD Zen 2 */
    ANVIL_CPU_X86_64_ZEN3,           /* AMD Zen 3 */
    ANVIL_CPU_X86_64_ZEN4,           /* AMD Zen 4 */
    ANVIL_CPU_X86_64_K8_SSE3,        /* AMD K8 revision E and later (SSE3) */
    ANVIL_CPU_X86_64_PILEDRIVER,     /* AMD Piledriver (Bulldozer with FMA3, BMI1) */
    ANVIL_CPU_X86_64_V2 = 4540,      /* x86-64-v2 level (SSE4.2, POPCNT, CMPXCHG16B) */
    ANVIL_CPU_X86_64_V3,             /* x86-64-v3 level (AVX2, FMA, BMI1/2, F16C, LZCNT, MOVBE) */
    ANVIL_CPU_X86_64_V4,             /* x86-64-v4 level (AVX-512 F/CD/BW/DQ/VL) */
    ANVIL_CPU_X86_64_SKYLAKE_AVX512, /* Intel Skylake-SP/X */
    ANVIL_CPU_X86_64_CASCADELAKE,    /* Intel Cascade Lake */
    ANVIL_CPU_X86_64_COOPERLAKE,     /* Intel Cooper Lake */
    ANVIL_CPU_X86_64_ICELAKE_SERVER, /* Intel Ice Lake-SP */
    ANVIL_CPU_X86_64_TIGERLAKE,      /* Intel Tiger Lake */
    ANVIL_CPU_X86_64_ROCKETLAKE,     /* Intel Rocket Lake */
    ANVIL_CPU_X86_64_SAPPHIRERAPIDS, /* Intel Sapphire Rapids */
    ANVIL_CPU_X86_64_EMERALDRAPIDS,  /* Intel Emerald Rapids */
    ANVIL_CPU_X86_64_GRANITERAPIDS,  /* Intel Granite Rapids */
    ANVIL_CPU_X86_64_DIAMONDRAPIDS,  /* Intel Diamond Rapids */
    ANVIL_CPU_X86_64_RAPTORLAKE,     /* Intel Raptor Lake */
    ANVIL_CPU_X86_64_METEORLAKE,     /* Intel Meteor Lake */
    ANVIL_CPU_X86_64_ARROWLAKE,      /* Intel Arrow Lake */
    ANVIL_CPU_X86_64_ARROWLAKE_S,    /* Intel Arrow Lake-S */
    ANVIL_CPU_X86_64_LUNARLAKE,      /* Intel Lunar Lake */
    ANVIL_CPU_X86_64_PANTHERLAKE,    /* Intel Panther Lake */
    ANVIL_CPU_X86_64_SIERRAFOREST,   /* Intel Sierra Forest */
    ANVIL_CPU_X86_64_CLEARWATERFOREST, /* Intel Clearwater Forest */
    ANVIL_CPU_X86_64_ZEN5,           /* AMD Zen 5 */
    
    /* Motorola 68000 family and ColdFire (5000 to 5499) */
    ANVIL_CPU_M68K_68000 = 5000,     /* MC68000 */
    ANVIL_CPU_M68K_68010,            /* MC68010 */
    ANVIL_CPU_M68K_68020,            /* MC68020 with a 68881/68882 FPU */
    ANVIL_CPU_M68K_68030,            /* MC68030 with a 68881/68882 FPU */
    ANVIL_CPU_M68K_68040,            /* MC68040 (integrated FPU) */
    ANVIL_CPU_M68K_68060,            /* MC68060 (integrated FPU) */
    ANVIL_CPU_M68K_CPU32,            /* CPU32 (68332 family), no FPU */
    ANVIL_CPU_M68K_5206,             /* ColdFire MCF5206 (ISA_A, no divide unit) */
    ANVIL_CPU_M68K_5208,             /* ColdFire MCF5208 (ISA_A+, divide unit) */
    ANVIL_CPU_M68K_5475,             /* ColdFire MCF5475 (V4e: ISA_B, divide unit, FPU) */

    ANVIL_CPU_COUNT
} anvil_cpu_model_t;

/* ============================================================================
 * CPU Feature Flags
 * ============================================================================
 * Each architecture has its own feature namespace (bits 0-63).
 * Features are stored per-architecture, allowing up to 64 features each.
 * This design is scalable - each architecture can grow independently.
 */

typedef uint64_t anvil_cpu_features_t;

/* ----------------------------------------------------------------------------
 * PowerPC Features (bits 0-63, PPC namespace)
 * ---------------------------------------------------------------------------- */
#define ANVIL_FEATURE_PPC_ALTIVEC       (1ULL << 0)   /* AltiVec/VMX SIMD */
#define ANVIL_FEATURE_PPC_VSX           (1ULL << 1)   /* VSX (Vector-Scalar) */
#define ANVIL_FEATURE_PPC_DFP           (1ULL << 2)   /* Decimal Floating Point */
#define ANVIL_FEATURE_PPC_POPCNTD       (1ULL << 3)   /* popcntd instruction */
#define ANVIL_FEATURE_PPC_CMPB          (1ULL << 4)   /* cmpb instruction */
#define ANVIL_FEATURE_PPC_FPRND         (1ULL << 5)   /* FP round instructions */
#define ANVIL_FEATURE_PPC_MFTB          (1ULL << 6)   /* mftb instruction */
#define ANVIL_FEATURE_PPC_ISEL          (1ULL << 7)   /* isel instruction */
#define ANVIL_FEATURE_PPC_LDBRX         (1ULL << 8)   /* ldbrx/stdbrx instructions */
#define ANVIL_FEATURE_PPC_FCPSGN        (1ULL << 9)   /* fcpsgn instruction */
#define ANVIL_FEATURE_PPC_HTM           (1ULL << 10)  /* Hardware Transactional Memory */
#define ANVIL_FEATURE_PPC_POWER8_VEC    (1ULL << 11)  /* POWER8 vector extensions */
#define ANVIL_FEATURE_PPC_POWER9_VEC    (1ULL << 12)  /* POWER9 vector extensions */
#define ANVIL_FEATURE_PPC_MMA           (1ULL << 13)  /* Matrix-Multiply Assist (POWER10) */
#define ANVIL_FEATURE_PPC_PCREL         (1ULL << 14)  /* PC-relative addressing (POWER10) */
#define ANVIL_FEATURE_PPC_64BIT         (1ULL << 15)  /* 64-bit implementation: fcfid, fctidz */
#define ANVIL_FEATURE_PPC_FPCVT         (1ULL << 16)  /* ISA 2.06 fcfids/fcfidu(s), fctiwuz/fctiduz */
#define ANVIL_FEATURE_PPC_FSQRT         (1ULL << 17)  /* optional fsqrt/fsqrts (970, POWER3 and later) */
#define ANVIL_FEATURE_PPC_ISA300        (1ULL << 18)  /* ISA 3.0 fixed point: maddld, cnttzw/cnttzd, mod, extswsli (POWER9 and later) */
#define ANVIL_FEATURE_PPC_POPCNTB       (1ULL << 19)  /* ISA 2.02 popcntb: bytes' population counts (POWER5 and later) */
#define ANVIL_FEATURE_PPC_ISA310        (1ULL << 20)  /* ISA 3.1 fixed point: brh/brw/brd, setbc family (POWER10) */
#define ANVIL_FEATURE_PPC_GFXOPT        (1ULL << 21)  /* graphics group: fsel, fres, frsqrte, stfiwx */
#define ANVIL_FEATURE_PPC_MFOCRF        (1ULL << 22)  /* one-field mfocrf/mtocrf */
#define ANVIL_FEATURE_PPC_LFIWAX        (1ULL << 23)  /* lfiwax (ISA 2.05) */
#define ANVIL_FEATURE_PPC_DIRECT_MOVE   (1ULL << 24)  /* GPR-VSR moves: mtvsrd, mfvsrd (ISA 2.07) */
#define ANVIL_FEATURE_PPC_PARTWORD_ATOMICS (1ULL << 25) /* lbarx/lharx, stbcx./sthcx. (ISA 2.07) */
#define ANVIL_FEATURE_PPC_PREFIXED      (1ULL << 26)  /* prefixed instructions: pld, paddi (ISA 3.1) */
#define ANVIL_FEATURE_PPC_POWER10_VEC   (1ULL << 27)  /* ISA 3.1 vector instructions */
#define ANVIL_FEATURE_PPC_64BIT_MODE    (1ULL << 28)  /* 64-bit mode: doubleword general registers (mfvsrd, mulhd, rotld) */
#define ANVIL_FEATURE_PPC_ISA207        (1ULL << 29)  /* ISA 2.07 (POWER8): little-endian integer accesses at any address */
/* Room for 34 more PPC features (bits 30-63) */

/* ----------------------------------------------------------------------------
 * IBM Mainframe Features (bits 0-63, z/Arch namespace)
 * ---------------------------------------------------------------------------- */
#define ANVIL_FEATURE_ZARCH_DFP         (1ULL << 0)   /* Decimal Floating Point */
#define ANVIL_FEATURE_ZARCH_EIMM        (1ULL << 1)   /* Extended Immediate */
#define ANVIL_FEATURE_ZARCH_GIE         (1ULL << 2)   /* General Instructions Extension */
#define ANVIL_FEATURE_ZARCH_HFP_EXT     (1ULL << 3)   /* HFP Extensions */
#define ANVIL_FEATURE_ZARCH_HIGHWORD    (1ULL << 4)   /* High-word facility */
#define ANVIL_FEATURE_ZARCH_INTERLOCKED (1ULL << 5)   /* Interlocked access */
#define ANVIL_FEATURE_ZARCH_LOADSTORE   (1ULL << 6)   /* Load/Store on Condition */
#define ANVIL_FEATURE_ZARCH_MISCEXT     (1ULL << 7)   /* Miscellaneous Extensions */
#define ANVIL_FEATURE_ZARCH_MISCEXT2    (1ULL << 8)   /* Miscellaneous Extensions 2 */
#define ANVIL_FEATURE_ZARCH_MISCEXT3    (1ULL << 9)   /* Miscellaneous Extensions 3 */
#define ANVIL_FEATURE_ZARCH_POPCOUNT    (1ULL << 10)  /* Population count */
#define ANVIL_FEATURE_ZARCH_VECTOR      (1ULL << 11)  /* Vector facility */
#define ANVIL_FEATURE_ZARCH_VECTOR_ENH1 (1ULL << 12)  /* Vector enhancements 1 */
#define ANVIL_FEATURE_ZARCH_VECTOR_ENH2 (1ULL << 13)  /* Vector enhancements 2 */
#define ANVIL_FEATURE_ZARCH_NNPA        (1ULL << 14)  /* Neural Network Processing Assist */
#define ANVIL_FEATURE_ZARCH_BFP         (1ULL << 15)  /* IEEE binary floating point (S/390 G5+) */
#define ANVIL_FEATURE_ZARCH_IMMREL      (1ULL << 16)  /* Relative-and-immediate: AHI/CHI/MHI/LHI, BRC (ESA/390 G1+) */
#define ANVIL_FEATURE_ZARCH_DISTINCT    (1ULL << 17)  /* Distinct operands: ARK/AHIK/SLLK... (z196) */
#define ANVIL_FEATURE_ZARCH_LONGDISP    (1ULL << 18)  /* Long displacement: signed 20-bit D(X,B), LY/STY... (z990) */
#define ANVIL_FEATURE_ZARCH_FPEXT       (1ULL << 19)  /* Floating-point extension: CELFBR, CLFDBR... unsigned conversions (z196) */
#define ANVIL_FEATURE_ZARCH_LOADSTORE2  (1ULL << 20)  /* Load/store on condition 2: LOCHI, LOCGHI, STOCFH (z13) */
#define ANVIL_FEATURE_ZARCH_INTERLOCKED2 (1ULL << 21) /* Interlocked access 2: NI/OI/XI and NIY... interlocked (zEC12) */
#define ANVIL_FEATURE_ZARCH_HFPM        (1ULL << 22)  /* HFP multiply-add/subtract: MAER, MADR... (z990) */
#define ANVIL_FEATURE_ZARCH_EXECUTE_EXT (1ULL << 23)  /* Execute extensions: EXRL (z10) */
#define ANVIL_FEATURE_ZARCH_STRING      (1ULL << 24)  /* String instructions: CLST, MVST, SRST (ESA/390) */
#define ANVIL_FEATURE_ZARCH_CMPMVE      (1ULL << 25)  /* Compare and move extended: CLCLE, MVCLE (ESA/390) */
#define ANVIL_FEATURE_ZARCH_DFP_ZONED   (1ULL << 26)  /* DFP zoned conversion: CDZT, CZDT (zEC12) */
#define ANVIL_FEATURE_ZARCH_DFP_PACKED  (1ULL << 27)  /* DFP packed conversion: CDPT, CPDT (z13) */
#define ANVIL_FEATURE_ZARCH_LZRB        (1ULL << 28)  /* Load and zero rightmost byte: LZRG, LLZRGF (z13) */
#define ANVIL_FEATURE_ZARCH_VECTOR_PD   (1ULL << 29)  /* Vector packed decimal: VAP, VSP, VMP, VDP (z14) */
#define ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH (1ULL << 30) /* Vector packed decimal enhancement (z15) */
#define ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH2 (1ULL << 31) /* Vector packed decimal enhancement 2: VSRPR, VUPKZH (z16) */
#define ANVIL_FEATURE_ZARCH_VECTOR_PD_ENH3 (1ULL << 32) /* Vector packed decimal enhancement 3: VTZ, 128-bit conversions (z17) */
#define ANVIL_FEATURE_ZARCH_VECTOR_ENH3 (1ULL << 33)  /* Vector enhancements 3: VGEM, 128-bit lanes (z17) */
#define ANVIL_FEATURE_ZARCH_MISCEXT4    (1ULL << 34)  /* Miscellaneous extensions 4: BDEPG, BEXTG, CLZG (z17) */
/* z/Architecture mode: 64-bit registers and z/Architecture's own
 * instructions (LPGR, RLL/RLLG, MLR/MLGR, BRCL, LARL, FLOGR, POPCNT, LRV*,
 * STRV*; z900). */
#define ANVIL_FEATURE_ZARCH_64BIT       (1ULL << 35)
#define ANVIL_FEATURE_ZARCH_FPR_GR      (1ULL << 36)  /* FPR-GR transfer: LDGR, LGDR (z9 EC/BC on; STFLE bit 41) */
#define ANVIL_FEATURE_ZARCH_FAST_SERIAL (1ULL << 37)  /* Fast-BCR-serialization: BCR 14,0 (z196; STFLE bit 45) */
/* Room for 26 more z/Arch features (bits 38 to 63) */

/* ----------------------------------------------------------------------------
 * ARM64 Features (bits 0-63, ARM64 namespace)
 * ---------------------------------------------------------------------------- */
#define ANVIL_FEATURE_ARM64_NEON        (1ULL << 0)   /* NEON SIMD (always on ARMv8) */
#define ANVIL_FEATURE_ARM64_FP16        (1ULL << 1)   /* Half-precision FP */
#define ANVIL_FEATURE_ARM64_DOTPROD     (1ULL << 2)   /* Dot product instructions */
#define ANVIL_FEATURE_ARM64_ATOMICS     (1ULL << 3)   /* LSE atomics */
#define ANVIL_FEATURE_ARM64_CRC32       (1ULL << 4)   /* CRC32 instructions */
#define ANVIL_FEATURE_ARM64_SHA1        (1ULL << 5)   /* SHA-1 crypto */
#define ANVIL_FEATURE_ARM64_SHA256      (1ULL << 6)   /* SHA-256 crypto */
#define ANVIL_FEATURE_ARM64_AES         (1ULL << 7)   /* AES crypto */
#define ANVIL_FEATURE_ARM64_SVE         (1ULL << 8)   /* Scalable Vector Extension */
#define ANVIL_FEATURE_ARM64_SVE2        (1ULL << 9)   /* SVE2 */
#define ANVIL_FEATURE_ARM64_BF16        (1ULL << 10)  /* BFloat16 */
#define ANVIL_FEATURE_ARM64_I8MM        (1ULL << 11)  /* Int8 matrix multiply */
#define ANVIL_FEATURE_ARM64_RCPC        (1ULL << 12)  /* Release Consistent processor consistent */
#define ANVIL_FEATURE_ARM64_JSCVT       (1ULL << 13)  /* JavaScript conversion */
#define ANVIL_FEATURE_ARM64_FCMA        (1ULL << 14)  /* Complex number multiply-add */
#define ANVIL_FEATURE_ARM64_SME         (1ULL << 15)  /* Scalable Matrix Extension */
#define ANVIL_FEATURE_ARM64_LSE2        (1ULL << 16)  /* LSE2: single-copy atomic 16-byte LDP/STP, unaligned atomicity */
#define ANVIL_FEATURE_ARM64_RCPC2       (1ULL << 17)  /* LDAPUR/STLUR with immediate offsets */
#define ANVIL_FEATURE_ARM64_RCPC3       (1ULL << 18)  /* LDAP1/STL1, LDIAPP/STILP */
#define ANVIL_FEATURE_ARM64_SHA3        (1ULL << 19)  /* SHA-3 and SHA-512 (EOR3, RAX1, XAR, BCAX) */
#define ANVIL_FEATURE_ARM64_SM4         (1ULL << 20)  /* SM3/SM4 */
#define ANVIL_FEATURE_ARM64_FHM         (1ULL << 21)  /* FMLAL/FMLSL half-precision widening multiply-add */
#define ANVIL_FEATURE_ARM64_SVE2P1      (1ULL << 22)  /* SVE2.1 */
#define ANVIL_FEATURE_ARM64_SVE_BITPERM (1ULL << 23)  /* SVE BDEP/BEXT/BGRP */
#define ANVIL_FEATURE_ARM64_SME2        (1ULL << 24)  /* SME2 */
#define ANVIL_FEATURE_ARM64_FLAGM       (1ULL << 25)  /* CFINV, RMIF, SETF8/16 */
#define ANVIL_FEATURE_ARM64_CSSC        (1ULL << 26)  /* scalar ABS, CNT, CTZ, SMAX/SMIN/UMAX/UMIN */
#define ANVIL_FEATURE_ARM64_MOPS        (1ULL << 27)  /* CPYF, CPY and SET memory copy and set sequences */
#define ANVIL_FEATURE_ARM64_FRINTTS     (1ULL << 28)  /* FRINT32/64 Z/X */
#define ANVIL_FEATURE_ARM64_PAUTH       (1ULL << 29)  /* pointer authentication */
#define ANVIL_FEATURE_ARM64_BTI         (1ULL << 30)  /* branch target identification */
#define ANVIL_FEATURE_ARM64_LS64        (1ULL << 31)  /* LD64B/ST64B 64-byte loads and stores */
#define ANVIL_FEATURE_ARM64_CPA         (1ULL << 32)  /* checked pointer arithmetic (ADDPT, MADDPT) */
#define ANVIL_FEATURE_ARM64_RDM         (1ULL << 33)  /* SQRDMLAH/SQRDMLSH */
/* Room for 30 more ARM64 features (bits 34-63) */

/* ----------------------------------------------------------------------------
 * x86/x86-64 Features (bits 0-63, x86 namespace)
 * ---------------------------------------------------------------------------- */
#define ANVIL_FEATURE_X86_MMX           (1ULL << 0)   /* MMX */
#define ANVIL_FEATURE_X86_SSE           (1ULL << 1)   /* SSE */
#define ANVIL_FEATURE_X86_SSE2          (1ULL << 2)   /* SSE2 */
#define ANVIL_FEATURE_X86_SSE3          (1ULL << 3)   /* SSE3 */
#define ANVIL_FEATURE_X86_SSSE3         (1ULL << 4)   /* SSSE3 */
#define ANVIL_FEATURE_X86_SSE41         (1ULL << 5)   /* SSE4.1 */
#define ANVIL_FEATURE_X86_SSE42         (1ULL << 6)   /* SSE4.2 */
#define ANVIL_FEATURE_X86_AVX           (1ULL << 7)   /* AVX */
#define ANVIL_FEATURE_X86_AVX2          (1ULL << 8)   /* AVX2 */
#define ANVIL_FEATURE_X86_AVX512F       (1ULL << 9)   /* AVX-512 Foundation */
#define ANVIL_FEATURE_X86_FMA           (1ULL << 10)  /* FMA3 */
#define ANVIL_FEATURE_X86_BMI1          (1ULL << 11)  /* Bit Manipulation 1 */
#define ANVIL_FEATURE_X86_BMI2          (1ULL << 12)  /* Bit Manipulation 2 */
#define ANVIL_FEATURE_X86_POPCNT        (1ULL << 13)  /* Population count */
#define ANVIL_FEATURE_X86_LZCNT         (1ULL << 14)  /* Leading zero count */
#define ANVIL_FEATURE_X86_MOVBE         (1ULL << 15)  /* MOVBE instruction */
#define ANVIL_FEATURE_X86_CMOV          (1ULL << 16)  /* CMOVcc, FCOMI/FUCOMI (P6 family) */
#define ANVIL_FEATURE_X86_I486          (1ULL << 17)  /* CMPXCHG, XADD, BSWAP (i486 and later) */
#define ANVIL_FEATURE_X86_CX8           (1ULL << 18)  /* CMPXCHG8B (Pentium and later) */
#define ANVIL_FEATURE_X86_CX16          (1ULL << 19)  /* CMPXCHG16B (64-bit mode only) */
#define ANVIL_FEATURE_X86_SSE4A         (1ULL << 20)  /* AMD SSE4a: EXTRQ/INSERTQ, MOVNTSS/SD */
#define ANVIL_FEATURE_X86_F16C          (1ULL << 21)  /* VCVTPH2PS/VCVTPS2PH half-precision conversions */
#define ANVIL_FEATURE_X86_ADX           (1ULL << 22)  /* ADCX/ADOX */
#define ANVIL_FEATURE_X86_AES           (1ULL << 23)  /* AES-NI */
#define ANVIL_FEATURE_X86_PCLMUL        (1ULL << 24)  /* PCLMULQDQ carry-less multiply */
#define ANVIL_FEATURE_X86_SHA           (1ULL << 25)  /* SHA-1/SHA-256 extensions */
#define ANVIL_FEATURE_X86_VAES          (1ULL << 26)  /* VEX/EVEX 256/512-bit AES */
#define ANVIL_FEATURE_X86_VPCLMULQDQ    (1ULL << 27)  /* VEX/EVEX 256/512-bit carry-less multiply */
#define ANVIL_FEATURE_X86_GFNI          (1ULL << 28)  /* Galois-field affine and multiply instructions */
#define ANVIL_FEATURE_X86_AVX512CD      (1ULL << 29)  /* AVX-512 conflict detection */
#define ANVIL_FEATURE_X86_AVX512BW      (1ULL << 30)  /* AVX-512 byte and word lanes */
#define ANVIL_FEATURE_X86_AVX512DQ      (1ULL << 31)  /* AVX-512 doubleword and quadword extensions */
#define ANVIL_FEATURE_X86_AVX512VL      (1ULL << 32)  /* AVX-512 forms on 128/256-bit registers */
#define ANVIL_FEATURE_X86_AVX512VNNI    (1ULL << 33)  /* AVX-512 VPDPBUSD/VPDPWSSD dot products */
#define ANVIL_FEATURE_X86_AVX512BF16    (1ULL << 34)  /* AVX-512 bfloat16 conversions and dot product */
#define ANVIL_FEATURE_X86_AVX512FP16    (1ULL << 35)  /* AVX-512 half-precision arithmetic */
#define ANVIL_FEATURE_X86_AVX512VBMI    (1ULL << 36)  /* AVX-512 byte permutes (VPERMB, VPMULTISHIFTQB) */
#define ANVIL_FEATURE_X86_AVX512VBMI2   (1ULL << 37)  /* AVX-512 compress/expand of bytes and words, double shifts */
#define ANVIL_FEATURE_X86_AVX512BITALG  (1ULL << 38)  /* AVX-512 byte/word population count, bit shuffle */
#define ANVIL_FEATURE_X86_AVX512VPOPCNTDQ (1ULL << 39) /* AVX-512 doubleword/quadword population count */
#define ANVIL_FEATURE_X86_AVX512IFMA    (1ULL << 40)  /* AVX-512 52-bit integer multiply-add */
#define ANVIL_FEATURE_X86_AVXVNNI       (1ULL << 41)  /* VEX-encoded VPDPBUSD/VPDPWSSD */
#define ANVIL_FEATURE_X86_AVXIFMA       (1ULL << 42)  /* VEX-encoded 52-bit integer multiply-add */
#define ANVIL_FEATURE_X86_AVXVNNIINT8   (1ULL << 43)  /* VEX-encoded signed/unsigned byte dot products */
#define ANVIL_FEATURE_X86_AVX10_1       (1ULL << 44)  /* AVX10.1: the Sapphire Rapids AVX-512 set */
#define ANVIL_FEATURE_X86_AVX10_2       (1ULL << 45)  /* AVX10.2 */
#define ANVIL_FEATURE_X86_APX           (1ULL << 46)  /* APX_F: 32 GPRs, NDD, NF (64-bit mode only) */
#define ANVIL_FEATURE_X86_CMPCCXADD     (1ULL << 47)  /* CMPccXADD (64-bit mode only) */
/* Room for 16 more x86 features (bits 48-63) */

/* How a CPU model runs instructions, for instruction scheduling: each
 * instruction class has a latency (cycles from its issue until an
 * instruction reading its result may issue) and an occupancy (cycles its
 * unit accepts nothing else: 1 for a pipelined unit, more for a divider
 * that is not), on the unit its class names (anvil_sched_class_unit).  A
 * model gives the issue width, how many units of each kind the core has,
 * and whether it issues in program order.  Numbers are coarse (within a
 * cycle or two of the vendors' optimization manuals and LLVM's scheduling
 * models); a CPU model without one (the generic models and the
 * architecture levels) is never scheduled. */

typedef enum {
    ANVIL_SCHED_UNIT_INTEGER,    /* integer arithmetic, logic, shifts, multiplies, divides */
    ANVIL_SCHED_UNIT_MEMORY,     /* loads and stores */
    ANVIL_SCHED_UNIT_FP_VECTOR,  /* floating point and vectors */
    ANVIL_SCHED_UNIT_BRANCH,     /* branches */
    ANVIL_SCHED_UNIT_COUNT
} anvil_sched_unit_t;

typedef enum {
    ANVIL_SCHED_ALU,      /* integer add, logic, shifts, moves, compares, extensions, selects, addresses */
    ANVIL_SCHED_MUL,      /* integer multiply */
    ANVIL_SCHED_DIV,      /* integer divide and remainder */
    ANVIL_SCHED_LOAD,     /* load (latency to an integer reader) */
    ANVIL_SCHED_STORE,
    ANVIL_SCHED_FP_ADD,   /* FP add, subtract, compare, conversions, absolute value */
    ANVIL_SCHED_FP_MUL,   /* FP multiply and fused multiply-add */
    ANVIL_SCHED_FP_DIV,   /* FP divide and square root */
    ANVIL_SCHED_VECTOR,   /* integer lanes, shuffles, splats, reductions */
    ANVIL_SCHED_BRANCH,
    ANVIL_SCHED_CLASS_COUNT
} anvil_sched_class_t;

typedef struct {
    uint8_t latency;
    uint8_t occupancy;
} anvil_sched_timing_t;

typedef struct {
    const char *name;
    uint8_t issue_width;     /* instructions issued per cycle */
    bool in_order;           /* issues in program order: a stall waits for its operands */
    uint8_t units[ANVIL_SCHED_UNIT_COUNT];
    anvil_sched_timing_t timing[ANVIL_SCHED_CLASS_COUNT];
} anvil_sched_model_t;

/* The unit an instruction class runs on. */
anvil_sched_unit_t anvil_sched_class_unit(anvil_sched_class_t sched_class);
/* Motorola 68000 family and ColdFire features (bits 0 to 63, the m68k namespace). */
#define ANVIL_FEATURE_M68K_MUL32        (1ULL << 0)   /* muls.l/mulu.l 32x32->32 (68020+, CPU32, ColdFire) */
#define ANVIL_FEATURE_M68K_MUL64        (1ULL << 1)   /* muls.l/mulu.l 32x32->64 into Dh:Dl (68020 to 68040, CPU32) */
#define ANVIL_FEATURE_M68K_DIV32        (1ULL << 2)   /* divs.l/divu.l and their remainders (68020+, CPU32, ColdFire divide unit) */
#define ANVIL_FEATURE_M68K_EXTB         (1ULL << 3)   /* extb.l (68020+, CPU32, ColdFire) */
#define ANVIL_FEATURE_M68K_FPU          (1ULL << 4)   /* a floating-point unit */
#define ANVIL_FEATURE_M68K_FPU_ROUNDING (1ULL << 5)   /* fsadd/fdadd-style single and double rounding forms (68040, 68060, ColdFire) */
#define ANVIL_FEATURE_M68K_COLDFIRE     (1ULL << 6)   /* ColdFire ISA: no byte/word arithmetic, reduced addressing, double-only FPU */
#define ANVIL_FEATURE_M68K_ISA_B        (1ULL << 7)   /* ColdFire ISA_B: mvs/mvz */
#define ANVIL_FEATURE_M68K_CAS          (1ULL << 8)   /* cas.b/cas.w/cas.l compare-and-swap (68020 to 68060) */
#define ANVIL_FEATURE_M68K_UNALIGNED    (1ULL << 9)   /* word and long accesses at odd addresses (68020+, ColdFire) */
#define ANVIL_FEATURE_M68K_SCALED_INDEX (1ULL << 10)  /* (d8,An,Xn*2), (d8,An,Xn*4) (68020+, CPU32, ColdFire) */
#define ANVIL_FEATURE_M68K_SCALED_INDEX8 (1ULL << 11) /* (d8,An,Xn*8) (68020+, CPU32, ColdFire with an FPU) */
#define ANVIL_FEATURE_M68K_BARREL_SHIFT (1ULL << 12)  /* shifts in a time independent of the count (68020+, CPU32, ColdFire); the 68000 and 68010 take two cycles a bit */
/* Room for 51 more m68k features (bits 13 to 63) */

/* ============================================================================
 * Feature Helper Macros
 * ============================================================================ */

/* Check if a feature is present */
#define ANVIL_HAS_FEATURE(features, feature)  (((features) & (feature)) != 0)

/* Combine multiple features */
#define ANVIL_FEATURES(...)  (0ULL | __VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_CPU_H */
