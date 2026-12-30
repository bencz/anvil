/*
 * ANVIL - SystemZ family MachineIR backend interface (historical API names).
 *
 * S/370, S/370-XA, S/390, and z/Architecture use one lowering,
 * allocation, and emission pipeline. Target descriptors hold the
 * architectural and ABI facts that differ between variants. Implementation
 * components live under src/backend/systemz; these public names are retained
 * for source compatibility. HLASM and the linkages (ANVIL's arena, the OS
 * linkage, the Linux ELF ABI) are separate policies, not universal
 * properties of the instruction set.
 */

#ifndef ANVIL_MAINFRAME_MIR_H
#define ANVIL_MAINFRAME_MIR_H

#include "anvil.h"
#include "anvil_machine.h"
#include "anvil_cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ANVIL_MAINFRAME_VARIANT_S370 = 0,
    ANVIL_MAINFRAME_VARIANT_S370_XA,
    ANVIL_MAINFRAME_VARIANT_S390,
    ANVIL_MAINFRAME_VARIANT_ZARCH,
    /* z/Architecture under the Linux s390x ELF ABI, printed for the GNU
     * assembler (ANVIL_ARCH_ZARCH with ANVIL_ABI_SYSV). */
    ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX,
    /* The standard OS linkage of MVS and z/OS (ANVIL_ABI_MVS_OS) on each
     * architecture: 72-byte save areas under 24 and 31 bits, F4SA under
     * 64. */
    ANVIL_MAINFRAME_VARIANT_S370_OS,
    ANVIL_MAINFRAME_VARIANT_S370_XA_OS,
    ANVIL_MAINFRAME_VARIANT_S390_OS,
    ANVIL_MAINFRAME_VARIANT_ZARCH_OS
} anvil_mainframe_variant_t;

typedef struct {
    anvil_mainframe_variant_t variant;
    anvil_arch_t arch;
    const char *name;
    unsigned ptr_size;
    unsigned addr_bits;
    unsigned word_size;
    unsigned num_fpr;
    unsigned save_area_size;
    unsigned fp_temp_offset;
    unsigned local_area_offset;
    /* Alignment of the frame's storage (bytes): the most a frame object
     * can rely on. */
    unsigned stack_alignment;
    /* The AMODE and RMODE the module declares (NULL: none, as Assembler XF
     * on S/370 has no such statements). */
    const char *amode;
    const char *rmode;
    anvil_fp_format_t fp_format;
    bool big_endian;
    bool has_64bit_gprs;
    /* Facilities that vary by processor model (BFP, HFP extensions,
     * extended immediates...) are CPU-model features (anvil_cpu.h). */
    int param_list_reg;
    int return_addr_reg;
    int return_gpr;
    int return_fpr;
    int base_reg;
    int save_area_reg;
    const int *alloc_gpr_regs;
    size_t num_alloc_gpr_regs;
    const int *alloc_fpr_regs;
    size_t num_alloc_fpr_regs;
    const int *scratch_gpr_regs;
    size_t num_scratch_gpr_regs;
    const int *scratch_fpr_regs;
    size_t num_scratch_fpr_regs;
    const struct anvil_systemz_abi_ops *abi_ops;
    const struct anvil_systemz_asm_ops *asm_ops;
} anvil_mainframe_target_desc_t;

const anvil_mainframe_target_desc_t *
anvil_mainframe_get_target_desc(anvil_mainframe_variant_t variant);

anvil_mir_func_t *anvil_mainframe_lower_func_to_mir(
    anvil_func_t *func,
    anvil_mainframe_variant_t variant);
bool anvil_mainframe_verify_mir_legal(
    const anvil_mir_func_t *mir,
    anvil_mainframe_variant_t variant,
    char *error,
    size_t error_len);
/* As anvil_mainframe_regalloc_mir for a CPU model: the additional
 * floating-point registers exist only with ANVIL_FEATURE_ZARCH_BFP. */
bool anvil_mainframe_regalloc_mir_features(anvil_mir_func_t *mir,
                                           anvil_mainframe_variant_t variant,
                                           anvil_cpu_features_t features);
bool anvil_mainframe_regalloc_mir(anvil_mir_func_t *mir,
                                  anvil_mainframe_variant_t variant);
bool anvil_mainframe_emit_mir(const anvil_mir_func_t *mir,
                              anvil_mainframe_variant_t variant,
                              char **output,
                              size_t *len);
/* As anvil_mainframe_emit_mir, for a CPU with the given ANVIL_FEATURE_ZARCH_*
 * set (anvil_mainframe_emit_mir assumes the variant's default CPU); false
 * when the set lacks what the variant needs (its linkage's facilities, and
 * ANVIL_FEATURE_ZARCH_64BIT on a z/Architecture variant). */
bool anvil_mainframe_emit_mir_features(const anvil_mir_func_t *mir,
                                       anvil_mainframe_variant_t variant,
                                       anvil_cpu_features_t features,
                                       char **output,
                                       size_t *len);

anvil_error_t anvil_mainframe_codegen_func(anvil_backend_t *be,
                                           anvil_func_t *func,
                                           anvil_mainframe_variant_t variant,
                                           char **output,
                                           size_t *len);
anvil_error_t anvil_mainframe_codegen_module(anvil_backend_t *be,
                                             anvil_module_t *mod,
                                             anvil_mainframe_variant_t variant,
                                             char **output,
                                             size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_MAINFRAME_MIR_H */
