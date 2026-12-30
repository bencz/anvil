/* anvil-bench-gen KERNEL OUT.s [--arch=NAME] [--cpu=NAME[+feature|+nofeature...]] [-O0|-O1|-O2|-O3]
 * Builds one benchmark kernel with the ANVIL API and writes its assembly
 * for a Linux (System V) target. */
#include "kit.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_debug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SysV where the target has it (the C references' convention), the
 * target's own ABI otherwise. */
static const struct {
    const char *name;
    anvil_arch_t arch;
    anvil_abi_t abi;
} arches[] = {
    {"x86_64", ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV}, {"x86", ANVIL_ARCH_X86, ANVIL_ABI_SYSV},         {"arm64", ANVIL_ARCH_ARM64, ANVIL_ABI_SYSV},
    {"ppc64", ANVIL_ARCH_PPC64, ANVIL_ABI_SYSV},   {"ppc64le", ANVIL_ARCH_PPC64LE, ANVIL_ABI_SYSV}, {"ppc32", ANVIL_ARCH_PPC32, ANVIL_ABI_SYSV},
    /* z/Architecture under the Linux s390x ELF ABI. */
    {"s390x", ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV},
    {"m68k", ANVIL_ARCH_M68K, ANVIL_ABI_SYSV},
    /* HLASM output: for reading (run.sh does not assemble it). */
    {"zarch", ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT}, {"s390", ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT},   {"s370", ANVIL_ARCH_S370, ANVIL_ABI_DEFAULT},
};

static int usage(void)
{
    fprintf(stderr, "usage: anvil-bench-gen KERNEL OUT.s [--arch=NAME] [--cpu=NAME[+feature|+nofeature...]] [-O0|-O1|-O2|-O3] [--pie] [--print-reloc-model] [--ir] [--mir]\n"
                    "--pie emits position-independent code for an executable (the target's form, when it has one),\n"
                    "--print-reloc-model prints the kernel's relocation model (static, pie or pic) instead of its code,\n"
                    "--ir prints the optimized IR, --mir each function's MachineIR after allocation, to stderr\nkernels:");
    for (size_t i = 0; i < bench_num_kernels; i++)
        fprintf(stderr, " %s", bench_kernels[i].name);
    fprintf(stderr, "\n");
    return 2;
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return usage();
    const bench_kernel_t *kernel = NULL;
    for (size_t i = 0; i < bench_num_kernels; i++)
        if (strcmp(argv[1], bench_kernels[i].name) == 0)
            kernel = &bench_kernels[i];
    if (!kernel)
        return usage();

    anvil_arch_t arch = ANVIL_ARCH_X86_64;
    anvil_abi_t abi = ANVIL_ABI_SYSV;
    const char *cpu_name = NULL;
    bool dump_ir = false, dump_mir = false, pie = false, print_reloc_model = false;
    anvil_opt_level_t level = ANVIL_OPT_STANDARD;
    for (int i = 3; i < argc; i++) {
        bool known = false;
        for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++)
            if (strncmp(argv[i], "--arch=", 7) == 0 && strcmp(argv[i] + 7, arches[a].name) == 0) {
                arch = arches[a].arch;
                abi = arches[a].abi;
                known = true;
            }
        if (strcmp(argv[i], "--ir") == 0) {
            dump_ir = true;
            known = true;
        }
        if (strcmp(argv[i], "--pie") == 0) {
            pie = true;
            known = true;
        }
        if (strcmp(argv[i], "--print-reloc-model") == 0) {
            print_reloc_model = true;
            known = true;
        }
        if (strcmp(argv[i], "--mir") == 0) {
            dump_mir = true;
            known = true;
        }
        if (strncmp(argv[i], "--cpu=", 6) == 0) {
            cpu_name = argv[i] + 6;
            known = true;
        }
        if (argv[i][0] == '-' && argv[i][1] == 'O' && argv[i][2] >= '0' && argv[i][2] <= '3' && !argv[i][3]) {
            static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_BASIC, ANVIL_OPT_STANDARD, ANVIL_OPT_AGGRESSIVE};
            level = levels[argv[i][2] - '0'];
            known = true;
        }
        if (!known)
            return usage();
    }

    anvil_ctx_t *ctx = anvil_ctx_create();
    bool ready = ctx && anvil_ctx_set_target(ctx, arch) == ANVIL_OK && (abi == ANVIL_ABI_DEFAULT || anvil_ctx_set_abi(ctx, abi) == ANVIL_OK);
    if (!ready || anvil_ctx_get_arch_info(ctx) == NULL) {
        fprintf(stderr, "cannot set up the target: %s\n", ctx ? anvil_ctx_get_error(ctx) : anvil_error_string(ANVIL_ERR_NOMEM));
        return 1;
    }
    if (cpu_name && anvil_ctx_set_cpu_by_name(ctx, cpu_name) != ANVIL_OK) {
        fprintf(stderr, "%s\n", anvil_ctx_get_error(ctx));
        return 1;
    }
    if (pie && anvil_ctx_set_reloc_model(ctx, ANVIL_RELOC_PIE) != ANVIL_OK)
        anvil_ctx_clear_error(ctx);
    if (print_reloc_model) {
        anvil_reloc_model_t model = anvil_ctx_get_reloc_model(ctx);
        anvil_ctx_destroy(ctx);
        if (model != ANVIL_RELOC_STATIC && model != ANVIL_RELOC_PIE && model != ANVIL_RELOC_PIC) {
            fprintf(stderr, "relocation model %d has no name\n", (int)model);
            return 1;
        }
        printf("%s\n", model == ANVIL_RELOC_PIE ? "pie" : model == ANVIL_RELOC_PIC ? "pic" : "static");
        return 0;
    }
    anvil_ctx_set_opt_level(ctx, level);
    if (dump_mir)
        anvil_ctx_set_mir_dump(ctx, stderr);

    bench_t b = {.ctx = ctx};
    b.mod = anvil_module_create(ctx, kernel->name);
    b.void_type = anvil_type_void(ctx);
    b.i1 = anvil_type_i1(ctx);
    b.i8 = anvil_type_i8(ctx);
    b.u8 = anvil_type_u8(ctx);
    b.i16 = anvil_type_i16(ctx);
    b.u16 = anvil_type_u16(ctx);
    b.i32 = anvil_type_i32(ctx);
    b.u32 = anvil_type_u32(ctx);
    b.i64 = anvil_type_i64(ctx);
    b.f32 = anvil_type_f32(ctx);
    b.f64 = anvil_type_f64(ctx);
    const anvil_arch_info_t *info = anvil_ctx_get_arch_info(ctx);
    bool wide = info && info->ptr_size == 8;
    b.index = wide ? b.i64 : b.i32;
    b.uindex = wide ? anvil_type_u64(ctx) : b.u32;

    char *text = NULL;
    size_t len = 0;
    bool built = b.mod && kernel->build(&b);
    if (built && dump_ir && anvil_module_optimize(b.mod) == ANVIL_OK)
        anvil_dump_module(stderr, b.mod);
    if (!built || anvil_module_codegen(b.mod, &text, &len) != ANVIL_OK || !text) {
        fprintf(stderr, "%s: %s\n", kernel->name, anvil_ctx_get_error(ctx));
        return 1;
    }
    FILE *out = fopen(argv[2], "w");
    if (!out || fwrite(text, 1, len, out) != len || fclose(out) != 0) {
        fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    free(text);
    anvil_module_destroy(b.mod);
    anvil_ctx_destroy(ctx);
    return 0;
}
