#include "target.h"

#define MACROS(list) .macros = list, .macro_count = sizeof(list) / sizeof(list[0])
#define CPU_MACROS(list) .cpu_macros = list, .cpu_macro_count = sizeof(list) / sizeof(list[0])

/* Architecture, data model and byte order, spelled as GCC and Clang
 * predefine them for the same target. */

static const mcc_target_macro_t x86_macros[] = {
    { "__i386__", "1" },
    { "__i386", "1" },
    { "__ILP32__", "1" },
    { "__SIZEOF_POINTER__", "4" },
    { "__SIZEOF_LONG__", "4" },
    { "__LITTLE_ENDIAN__", "1" },
};

static const mcc_target_macro_t x86_64_macros[] = {
    { "__x86_64__", "1" },
    { "__x86_64", "1" },
    { "__amd64__", "1" },
    { "__amd64", "1" },
    { "__LP64__", "1" },
    { "_LP64", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__LITTLE_ENDIAN__", "1" },
};

static const mcc_target_macro_t windows_macros[] = {
    { "_WIN32", "1" },
    { "_WIN64", "1" },
    { "_M_X64", "100" },
    { "_M_AMD64", "100" },
    { "__x86_64__", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "4" },
    { "__LITTLE_ENDIAN__", "1" },
};

static const mcc_target_macro_t arm64_macros[] = {
    { "__aarch64__", "1" },
    { "__LP64__", "1" },
    { "_LP64", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__LITTLE_ENDIAN__", "1" },
};

static const mcc_target_macro_t darwin_macros[] = {
    { "__aarch64__", "1" },
    { "__arm64__", "1" },
    { "__APPLE__", "1" },
    { "__MACH__", "1" },
    { "__LP64__", "1" },
    { "_LP64", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__LITTLE_ENDIAN__", "1" },
};

static const mcc_target_macro_t ppc32_macros[] = {
    { "__powerpc__", "1" },
    { "__PPC__", "1" },
    { "_ARCH_PPC", "1" },
    { "__ILP32__", "1" },
    { "__SIZEOF_POINTER__", "4" },
    { "__SIZEOF_LONG__", "4" },
    { "__BIG_ENDIAN__", "1" },
};

static const mcc_target_macro_t ppc64_macros[] = {
    { "__powerpc__", "1" },
    { "__powerpc64__", "1" },
    { "__PPC64__", "1" },
    { "_ARCH_PPC", "1" },
    { "_ARCH_PPC64", "1" },
    { "_CALL_ELF", "1" },
    { "__LP64__", "1" },
    { "_LP64", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__BIG_ENDIAN__", "1" },
};

static const mcc_target_macro_t ppc64le_macros[] = {
    { "__powerpc__", "1" },
    { "__powerpc64__", "1" },
    { "__PPC64__", "1" },
    { "_ARCH_PPC", "1" },
    { "_ARCH_PPC64", "1" },
    { "_CALL_ELF", "2" },
    { "__LP64__", "1" },
    { "_LP64", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__LITTLE_ENDIAN__", "1" },
};

static const mcc_target_macro_t m68k_macros[] = {
    { "__m68k__", "1" },
    { "__mc68000__", "1" },
    { "__mc68000", "1" },
    { "__SIZEOF_POINTER__", "4" },
    { "__SIZEOF_LONG__", "4" },
    { "__BIG_ENDIAN__", "1" },
};

static const mcc_cpu_macro_t m68k_cpu_macros[] = {
    { "__mc68010__", ANVIL_CPU_M68K_68010, 0, 0 },
    { "__mc68010", ANVIL_CPU_M68K_68010, 0, 0 },
    { "__mc68020__", ANVIL_CPU_M68K_68020, 0, 0 },
    { "__mc68020", ANVIL_CPU_M68K_68020, 0, 0 },
    { "__mc68020__", ANVIL_CPU_M68K_CPU32, 0, 0 },
    { "__mc68020", ANVIL_CPU_M68K_CPU32, 0, 0 },
    { "__mc68030__", ANVIL_CPU_M68K_68030, 0, 0 },
    { "__mc68030", ANVIL_CPU_M68K_68030, 0, 0 },
    { "__mc68040__", ANVIL_CPU_M68K_68040, 0, 0 },
    { "__mc68040", ANVIL_CPU_M68K_68040, 0, 0 },
    { "__mc68060__", ANVIL_CPU_M68K_68060, 0, 0 },
    { "__mc68060", ANVIL_CPU_M68K_68060, 0, 0 },
    { "__mc68332__", ANVIL_CPU_M68K_CPU32, 0, 0 },
    { "__mc68332", ANVIL_CPU_M68K_CPU32, 0, 0 },
    { "__mcpu32__", ANVIL_CPU_M68K_CPU32, 0, 0 },
    { "__mcpu32", ANVIL_CPU_M68K_CPU32, 0, 0 },
    { "__mcfisaa__", ANVIL_CPU_M68K_5206, 0, 0 },
    { "__mcfisaaplus__", ANVIL_CPU_M68K_5208, 0, 0 },
    { "__mcfv2__", ANVIL_CPU_M68K_5206, 0, 0 },
    { "__mcfv2__", ANVIL_CPU_M68K_5208, 0, 0 },
    { "__mcfv4e__", ANVIL_CPU_M68K_5475, 0, 0 },
    { "__HAVE_68881__", ANVIL_CPU_GENERIC, ANVIL_FEATURE_M68K_FPU, ANVIL_FEATURE_M68K_COLDFIRE },
    { "__mcoldfire__", ANVIL_CPU_GENERIC, ANVIL_FEATURE_M68K_COLDFIRE, 0 },
    { "__mcffpu__", ANVIL_CPU_GENERIC, ANVIL_FEATURE_M68K_COLDFIRE | ANVIL_FEATURE_M68K_FPU, 0 },
    { "__mcfhwdiv__", ANVIL_CPU_GENERIC, ANVIL_FEATURE_M68K_COLDFIRE | ANVIL_FEATURE_M68K_DIV32, 0 },
    { "__mcfisab__", ANVIL_CPU_GENERIC, ANVIL_FEATURE_M68K_COLDFIRE | ANVIL_FEATURE_M68K_ISA_B, 0 },
};

static const mcc_target_macro_t mainframe31_macros[] = {
    { "__MVS__", "1" },
    { "__s390__", "1" },
    { "__SIZEOF_POINTER__", "4" },
    { "__SIZEOF_LONG__", "4" },
    { "__BIG_ENDIAN__", "1" },
};

static const mcc_target_macro_t zarch_macros[] = {
    { "__MVS__", "1" },
    { "__s390__", "1" },
    { "__s390x__", "1" },
    { "__LP64__", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__BIG_ENDIAN__", "1" },
};

static const mcc_target_macro_t s390x_macros[] = {
    { "__s390__", "1" },
    { "__s390x__", "1" },
    { "__zarch__", "1" },
    { "__LP64__", "1" },
    { "_LP64", "1" },
    { "__SIZEOF_POINTER__", "8" },
    { "__SIZEOF_LONG__", "8" },
    { "__BIG_ENDIAN__", "1" },
};

static const mcc_target_model_t x86_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .slow_library_move = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    MACROS(x86_macros),
};

static const mcc_target_model_t sysv_x64_model = {
    .abi = ANVIL_ABI_SYSV,
    .long_matches_pointer = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    .include_subdirectory = "targets/x86_64_sysv",
    MACROS(x86_64_macros),
};

static const mcc_target_model_t windows_x64_model = {
    .abi = ANVIL_ABI_WIN64,
    .long_matches_pointer = false,
    .native_aggregate_plans = true,
    .size_type = "unsigned long long",
    .ptrdiff_type = "long long",
    .wchar_type = "unsigned short",
    .include_subdirectory = "targets/windows",
    .ms_bitfields = true,
    MACROS(windows_macros),
};

static const mcc_target_model_t aapcs64_model = {
    .abi = ANVIL_ABI_SYSV,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "unsigned int",
    .include_subdirectory = "targets/aapcs64",
    .unnamed_bitfields_align = true,
    .volatile_bitfield_containers = true,
    MACROS(arm64_macros),
};

static const mcc_target_model_t darwin_model = {
    .abi = ANVIL_ABI_DARWIN,
    .include_subdirectory = "targets/darwin",
    .long_matches_pointer = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    MACROS(darwin_macros),
};

static const mcc_target_model_t ppc32_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    .include_subdirectory = "targets/ppc32_sysv",
    MACROS(ppc32_macros),
};

static const mcc_target_model_t ppc64_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    MACROS(ppc64_macros),
};

static const mcc_target_model_t ppc64le_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    MACROS(ppc64le_macros),
};

static const mcc_target_model_t m68k_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .bitfield_type_ignored = true,
    .empty_bitfield_align = 2,
    .size_type = "unsigned int",
    .ptrdiff_type = "int",
    .wchar_type = "long",
    MACROS(m68k_macros),
    CPU_MACROS(m68k_cpu_macros),
};

/* The MVS and z/OS targets run in EBCDIC: IBM-1047, z/OS XL C's default
 * code page, which GCCMVS and PDPCLIB agree with under MVS 3.8.  Under the
 * OS linkage the 31-bit ones declare the standard streams as PDPCLIB,
 * GCCMVS's C library, does. */
static const mcc_target_model_t mainframe31_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .exec_charset = MCC_CHARSET_IBM1047,
    .include_subdirectory = "targets/pdpclib",
    .include_abi = ANVIL_ABI_MVS_OS,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    MACROS(mainframe31_macros),
};

static const mcc_target_model_t zarch_model = {
    .abi = ANVIL_ABI_DEFAULT,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .exec_charset = MCC_CHARSET_IBM1047,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    MACROS(zarch_macros),
};

static const mcc_target_model_t s390x_model = {
    .abi = ANVIL_ABI_SYSV,
    .long_matches_pointer = true,
    .char_is_unsigned = true,
    .size_type = "unsigned long",
    .ptrdiff_type = "long",
    .wchar_type = "int",
    .include_subdirectory = "targets/s390x_linux",
    MACROS(s390x_macros),
};

const mcc_target_model_t *mcc_target_model(mcc_arch_t arch)
{
    switch (arch)
    {
    case MCC_ARCH_X86:
        return &x86_model;
    case MCC_ARCH_X86_64:
        return &sysv_x64_model;
    case MCC_ARCH_X86_64_WINDOWS:
        return &windows_x64_model;
    case MCC_ARCH_ARM64:
        return &aapcs64_model;
    case MCC_ARCH_ARM64_MACOS:
        return &darwin_model;
    case MCC_ARCH_PPC32:
        return &ppc32_model;
    case MCC_ARCH_M68K:
        return &m68k_model;
    case MCC_ARCH_PPC64:
        return &ppc64_model;
    case MCC_ARCH_PPC64LE:
        return &ppc64le_model;
    case MCC_ARCH_ZARCH:
        return &zarch_model;
    case MCC_ARCH_S390X:
        return &s390x_model;
    case MCC_ARCH_S370:
    case MCC_ARCH_S370_XA:
    case MCC_ARCH_S390:
    default:
        return &mainframe31_model;
    }
}

anvil_abi_t mcc_target_abi(const mcc_context_t *ctx)
{
    return ctx->options.abi != ANVIL_ABI_DEFAULT ? ctx->options.abi : mcc_target_model(ctx->options.arch)->abi;
}

const char *mcc_target_include_subdirectory(const mcc_context_t *ctx)
{
    const mcc_target_model_t *model = mcc_target_model(ctx->options.arch);
    if (model->include_abi != ANVIL_ABI_DEFAULT && mcc_target_abi(ctx) != model->include_abi)
        return NULL;
    return model->include_subdirectory;
}

const char *mcc_target_float_include_subdirectory(mcc_context_t *ctx)
{
    static const char *const by_format[] = {[ANVIL_FP_HFP] = "targets/hfp"};
    anvil_ctx_t *target = mcc_target_context(ctx);
    if (!target)
        return NULL;
    anvil_fp_format_t format = anvil_ctx_get_fp_format(target);
    anvil_ctx_destroy(target);
    return format >= 0 && (size_t)format < sizeof(by_format) / sizeof(by_format[0]) ? by_format[format] : NULL;
}

mcc_charset_t mcc_exec_charset(const mcc_context_t *ctx)
{
    mcc_charset_t charset = ctx->options.exec_charset != MCC_CHARSET_TARGET ? (mcc_charset_t)ctx->options.exec_charset
                                                                             : mcc_target_model(ctx->options.arch)->exec_charset;
    return charset != MCC_CHARSET_TARGET ? charset : MCC_CHARSET_UTF8;
}

anvil_ctx_t *mcc_target_context(mcc_context_t *ctx)
{
    anvil_arch_t arch = mcc_arch_to_anvil(ctx->options.arch);
    if (arch == ANVIL_ARCH_NONE) {
        mcc_error(ctx, "type layout requires an explicit valid target");
        return NULL;
    }
    anvil_error_t error;
    anvil_ctx_t *target = anvil_ctx_create_for_target(arch, &error);
    if (!target) {
        mcc_fatal(ctx, "Failed to create the target's ANVIL context: %s", anvil_error_string(error));
        return NULL;
    }
    anvil_abi_t abi = mcc_target_abi(ctx);
    if (abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(target, abi) != ANVIL_OK) {
        mcc_fatal(ctx, "Failed to select the target's ABI");
        anvil_ctx_destroy(target);
        return NULL;
    }
    /* An unknown -mcpu leaves the default model; code generation reports it. */
    if (ctx->options.cpu)
        (void)anvil_ctx_set_cpu_by_name(target, ctx->options.cpu);
    return target;
}
