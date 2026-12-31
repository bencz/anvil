/*
 * Regression tests for the shared IBM mainframe -> MachineIR backend path.
 */

#include "asm_text.h"
#include <anvil/anvil.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_mainframe_mir.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

static void check_contains(const char *text, const char *needle, const char *msg)
{
    CHECK(text && needle && strstr(text, needle) != NULL, msg);
}

static int hlasm_dynamic_frame_size(const char *text)
{
    const char *equ = text ? strstr(text, "#DYN EQU   ") : NULL;
    return equ ? atoi(equ + strlen("#DYN EQU   ")) : -1;
}

static size_t hlasm_store_offsets(const char *text, const char *opcode,
                                  int *offsets, size_t capacity)
{
    size_t count = 0;
    size_t opcode_len = strlen(opcode);
    const char *line = text;
    while (line && *line) {
        const char *end = strchr(line, '\n');
        if (!end) end = line + strlen(line);
        const char *found = strstr(line, opcode);
        if (found && found < end) {
            const char *comma = strchr(found + opcode_len, ',');
            if (comma && comma < end && count < capacity) {
                offsets[count++] = (int)strtol(comma + 1, NULL, 10);
            }
        }
        line = *end ? end + 1 : NULL;
    }
    return count;
}

static bool hlasm_has_lowercase_outside_literals(const char *text)
{
    bool in_literal = false;
    if (!text) return false;

    for (const char *p = text; *p; p++) {
        if (*p == '\'') {
            if (in_literal && p[1] == '\'') {
                p++;
                continue;
            }
            in_literal = !in_literal;
            continue;
        }
        if (!in_literal && *p >= 'a' && *p <= 'z') return true;
    }
    return false;
}

static anvil_ctx_t *new_mainframe_ctx(anvil_arch_t arch)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    CHECK(ctx != NULL, "context should be created");
    if (!ctx) return NULL;

    CHECK(anvil_ctx_set_target(ctx, arch) == ANVIL_OK,
          "mainframe target should be available");
    return ctx;
}

static anvil_func_t *build_iadd_func(anvil_ctx_t *ctx, anvil_module_t **out_mod,
                                     const char *module_name,
                                     const char *func_name,
                                     anvil_type_t *int_type)
{
    anvil_module_t *mod = anvil_module_create(ctx, module_name);
    CHECK(mod != NULL, "module should be created");
    if (!mod) return NULL;

    anvil_type_t *params[] = { int_type, int_type };
    anvil_type_t *fn_type = anvil_type_func(ctx, int_type, params, 2, false);
    anvil_func_t *fn = anvil_func_create(mod, func_name, fn_type,
                                         ANVIL_LINK_EXTERNAL);
    CHECK(fn != NULL, "integer add function should be created");
    if (fn) {
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *a = anvil_func_get_param(fn, 0);
        anvil_value_t *b = anvil_func_get_param(fn, 1);
        anvil_value_t *sum = anvil_build_add(ctx, a, b, "sum");
        anvil_build_ret(ctx, sum);
    }

    *out_mod = mod;
    return fn;
}

static void test_mainframe_descriptors_model_real_variants(void)
{
    const anvil_mainframe_target_desc_t *s370 =
        anvil_mainframe_get_target_desc(ANVIL_MAINFRAME_VARIANT_S370);
    const anvil_mainframe_target_desc_t *s370_xa =
        anvil_mainframe_get_target_desc(ANVIL_MAINFRAME_VARIANT_S370_XA);
    const anvil_mainframe_target_desc_t *s390 =
        anvil_mainframe_get_target_desc(ANVIL_MAINFRAME_VARIANT_S390);
    const anvil_mainframe_target_desc_t *zarch =
        anvil_mainframe_get_target_desc(ANVIL_MAINFRAME_VARIANT_ZARCH);

    CHECK(s370 && s370_xa && s390 && zarch,
          "all mainframe target descriptors should be available");
    if (!s370 || !s370_xa || !s390 || !zarch) return;

    CHECK(s370->arch == ANVIL_ARCH_S370 &&
          s370->addr_bits == 24 &&
          s370->word_size == 4 &&
          s370->ptr_size == 4 &&
          s370->num_fpr == 4 &&
          s370->save_area_size == 72 &&
          s370->fp_format == ANVIL_FP_HFP &&
          s370->big_endian &&
          !s370->has_64bit_gprs &&
          !(anvil_cpu_model_features(anvil_arch_default_cpu(ANVIL_ARCH_S370)) & ANVIL_FEATURE_ZARCH_BFP),
          "S/370 descriptor should model 24-bit HFP-only MVS linkage");

    CHECK(s370_xa->arch == ANVIL_ARCH_S370_XA &&
          s370_xa->addr_bits == 31 &&
          s370_xa->word_size == 4 &&
          s370_xa->ptr_size == 4 &&
          s370_xa->save_area_size == 72 &&
          s370_xa->big_endian &&
          !s370_xa->has_64bit_gprs,
          "S/370-XA descriptor should model 31-bit MVS linkage");

    CHECK(s390->arch == ANVIL_ARCH_S390 &&
          s390->addr_bits == 31 &&
          s390->word_size == 4 &&
          s390->ptr_size == 4 &&
          s390->num_fpr == 16 &&
          !(anvil_cpu_model_features(ANVIL_CPU_S390_G4) & ANVIL_FEATURE_ZARCH_BFP) &&
          (anvil_cpu_model_features(ANVIL_CPU_S390_G5) & ANVIL_FEATURE_ZARCH_BFP),
          "S/390 descriptor should model 31-bit ESA/390; BFP arrives with the G5");

    CHECK(zarch->arch == ANVIL_ARCH_ZARCH &&
          zarch->addr_bits == 64 &&
          zarch->word_size == 8 &&
          zarch->ptr_size == 8 &&
          zarch->num_fpr == 16 &&
          zarch->save_area_size == 144 &&
          zarch->big_endian &&
          zarch->has_64bit_gprs &&
          (anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z900) & ANVIL_FEATURE_ZARCH_BFP) &&
          !(anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z900) & ANVIL_FEATURE_ZARCH_DFP) &&
          (anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z9) & ANVIL_FEATURE_ZARCH_DFP),
          "z/Architecture descriptor should model s390x/z 64-bit linkage");
}

static void test_s370_lowers_i32_add_through_mvs_parameter_list(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return;

    anvil_module_t *mod = NULL;
    anvil_func_t *fn = build_iadd_func(ctx, &mod, "s370_mir_iadd",
                                       "s370_iadd", anvil_type_i32(ctx));
    if (fn) {
        anvil_mir_func_t *mir =
            anvil_mainframe_lower_func_to_mir(fn, ANVIL_MAINFRAME_VARIANT_S370);
        CHECK(mir != NULL, "S/370 integer add should lower to MachineIR");
        if (mir) {
            CHECK(anvil_mir_num_instrs(mir) == 5,
                  "S/370 add should load two MVS params, add, copy return, ret");

            anvil_mir_instr_info_t arg0;
            anvil_mir_instr_info_t arg1;
            anvil_mir_instr_info_t add;
            anvil_mir_instr_info_t ret_copy;
            CHECK(anvil_mir_get_instr_info(mir, 0, &arg0),
                  "first S/370 parameter load should be inspectable");
            CHECK(anvil_mir_get_instr_info(mir, 1, &arg1),
                  "second S/370 parameter load should be inspectable");
            CHECK(anvil_mir_get_instr_info(mir, 2, &add),
                  "S/370 add instruction should be inspectable");
            CHECK(anvil_mir_get_instr_info(mir, 3, &ret_copy),
                  "S/370 return copy should be inspectable");

            CHECK(arg0.op == ANVIL_MIR_OP_INCOMING_STACK_ARG &&
                  arg0.has_imm && arg0.imm == 0,
                  "first S/370 argument should come from R1 parameter slot 0");
            CHECK(arg1.op == ANVIL_MIR_OP_INCOMING_STACK_ARG &&
                  arg1.has_imm && arg1.imm == 4,
                  "second S/370 argument should come from R1 parameter slot 4");
            CHECK(add.op == ANVIL_MIR_OP_ADD,
                  "S/370 integer add should use canonical MachineIR add");

            const anvil_mir_vreg_info_t *ret_info =
                anvil_mir_get_vreg_info(mir, ret_copy.def);
            CHECK(ret_info &&
                  ret_info->reg_class == ANVIL_MIR_REG_GPR &&
                  ret_info->size_bits == 32 &&
                  ret_info->has_fixed_reg &&
                  ret_info->fixed_phys_reg == 15,
                  "S/370 integer return value should be fixed to R15");

            CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S370),
                  "S/370 MachineIR regalloc should succeed");
            const anvil_regalloc_assignment_t *ret_assignment =
                anvil_mir_get_assignment(mir, ret_copy.def);
            CHECK(ret_assignment && !ret_assignment->spilled &&
                  ret_assignment->phys_reg == 15,
                  "S/370 return assignment should stay in R15");

            anvil_mir_func_destroy(mir);
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_zarch_lowers_and_emits_64bit_hlasm(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
    if (!ctx) return;

    anvil_module_t *mod = NULL;
    anvil_func_t *fn = build_iadd_func(ctx, &mod, "zarch_mir_iadd",
                                       "z_iadd64", anvil_type_i64(ctx));
    if (fn) {
        anvil_mir_func_t *mir =
            anvil_mainframe_lower_func_to_mir(fn, ANVIL_MAINFRAME_VARIANT_ZARCH);
        CHECK(mir != NULL, "z/Architecture integer add should lower to MachineIR");
        if (mir) {
            anvil_mir_instr_info_t arg0;
            anvil_mir_instr_info_t arg1;
            anvil_mir_instr_info_t add;
            CHECK(anvil_mir_get_instr_info(mir, 0, &arg0),
                  "first z/Architecture parameter load should be inspectable");
            CHECK(anvil_mir_get_instr_info(mir, 1, &arg1),
                  "second z/Architecture parameter load should be inspectable");
            CHECK(anvil_mir_get_instr_info(mir, 2, &add),
                  "z/Architecture add should be inspectable");
            CHECK(arg0.op == ANVIL_MIR_OP_INCOMING_STACK_ARG &&
                  arg0.has_imm && arg0.imm == 0,
                  "first z/Architecture argument should use parameter slot 0");
            CHECK(arg1.op == ANVIL_MIR_OP_INCOMING_STACK_ARG &&
                  arg1.has_imm && arg1.imm == 8,
                  "second z/Architecture argument should use parameter slot 8");
            CHECK(add.op == ANVIL_MIR_OP_ADD,
                  "z/Architecture integer add should use MachineIR add");

            CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH),
                  "z/Architecture MachineIR regalloc should succeed");

            char *asm_text = NULL;
            size_t asm_len = 0;
            CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH,
                                           &asm_text, &asm_len),
                  "z/Architecture MachineIR emitter should produce HLASM");
            CHECK(asm_text && asm_len > 0,
                  "z/Architecture HLASM output should be non-empty");
            if (asm_text) {
                check_contains(asm_text, "STMG  R14,R12,24(R13)",
                               "z/Architecture prologue should use 64-bit save area");
                check_contains(asm_text, "LARL  R12,Z_IADD64#LIT",
                               "z/Architecture prologue should base R12 on the literal pool");
                check_contains(asm_text, "Z_IADD64#LIT LTORG",
                               "z/Architecture literal pool should carry the base label");
                check_contains(asm_text, "LG    R",
                               "z/Architecture params should be loaded through R1 parameter list");
                check_contains(asm_text, "ALG   R",
                               "z/Architecture i64 add should use ALG (logical: no overflow interrupt), the second argument read in place");
                check_contains(asm_text, "BR    R14",
                               "z/Architecture epilogue should branch to R14");
                free(asm_text);
            }

            anvil_mir_func_destroy(mir);
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_s370_constant_gep_index_does_not_create_64bit_gpr(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return;

    anvil_module_t *mod = anvil_module_create(ctx, "s370_const_gep");
    CHECK(mod != NULL, "S/370 const GEP module should be created");
    if (mod) {
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *arr_type = anvil_type_array(ctx, i32, 4);
        anvil_type_t *fn_type = anvil_type_func(ctx, i32, NULL, 0, false);
        anvil_func_t *fn = anvil_func_create(mod, "s370_const_gep", fn_type,
                                             ANVIL_LINK_EXTERNAL);
        CHECK(fn != NULL, "S/370 const GEP function should be created");
        if (fn && arr_type) {
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *arr = anvil_build_alloca(ctx, arr_type, "arr");
            anvil_value_t *idx[] = { anvil_const_i64(ctx, 0),
                                     anvil_const_i64(ctx, 2) };
            anvil_value_t *slot =
                anvil_build_gep(ctx, arr_type, arr, idx, 2, "slot");
            anvil_build_store(ctx, anvil_const_i32(ctx, 99), slot);
            anvil_value_t *loaded = anvil_build_load(ctx, i32, slot, "loaded");
            anvil_build_ret(ctx, loaded);

            char *asm_text = NULL;
            size_t asm_len = 0;
            CHECK(anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK,
                  "S/370 const GEP should codegen without materializing an i64 GPR");
            CHECK(asm_text && asm_len > 0,
                  "S/370 const GEP output should be non-empty");
            free(asm_text);
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_s370_global_array_address_is_pointer_sized(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return;

    anvil_module_t *mod = anvil_module_create(ctx, "s370_global_array");
    CHECK(mod != NULL, "S/370 global array module should be created");
    if (mod) {
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *arr_type = anvil_type_array(ctx, i32, 10);
        anvil_value_t *global =
            anvil_module_add_global(mod, "arr", arr_type, ANVIL_LINK_EXTERNAL);
        anvil_type_t *fn_type = anvil_type_func(ctx, i32, NULL, 0, false);
        anvil_func_t *fn = anvil_func_create(mod, "s370_global_array",
                                             fn_type, ANVIL_LINK_EXTERNAL);
        CHECK(global != NULL, "S/370 global array should be created");
        CHECK(fn != NULL, "S/370 global array function should be created");
        if (global && fn) {
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *idx[] = { anvil_const_i64(ctx, 0),
                                     anvil_const_i64(ctx, 0) };
            anvil_value_t *slot =
                anvil_build_gep(ctx, arr_type, global, idx, 2, "slot");
            anvil_build_store(ctx, anvil_const_i32(ctx, 7), slot);
            anvil_build_ret(ctx, anvil_const_i32(ctx, 0));

            char *asm_text = NULL;
            size_t asm_len = 0;
            CHECK(anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK,
                  "S/370 global array address should lower as a pointer");
            CHECK(asm_text && asm_len > 0,
                  "S/370 global array output should be non-empty");
            if (asm_text) {
                check_contains(asm_text, "ARR",
                               "global array symbol should be emitted uppercase");
                free(asm_text);
            }
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_s370_i64_constant_store_uses_big_endian_word_halves(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return;

    anvil_module_t *mod = anvil_module_create(ctx, "s370_i64_store");
    CHECK(mod != NULL, "S/370 i64 store module should be created");
    if (mod) {
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_type_t *fn_type = anvil_type_func(ctx, i32, NULL, 0, false);
        anvil_func_t *fn = anvil_func_create(mod, "s370_i64_store", fn_type,
                                             ANVIL_LINK_EXTERNAL);
        CHECK(fn != NULL, "S/370 i64 store function should be created");
        if (fn) {
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *slot = anvil_build_alloca(ctx, i64, "slot");
            anvil_build_store(ctx, anvil_const_i64(ctx, 1234605616436508552LL),
                              slot);
            anvil_value_t *neg = anvil_build_neg(ctx, anvil_const_i64(ctx, 5),
                                                 "neg");
            anvil_build_store(ctx, neg, slot);
            /* Read in another block: a slot nothing reads loses its
             * stores, and one block would forward them. */
            anvil_block_t *next = anvil_block_create(fn, "next");
            anvil_build_br(ctx, next);
            anvil_set_insert_point(ctx, next);
            anvil_build_ret(ctx, anvil_build_trunc(ctx, anvil_build_load(ctx, i64, slot, "value"), i32, "low"));

            char *asm_text = NULL;
            size_t asm_len = 0;
            CHECK(anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK,
                  "S/370 i64 constant stores should codegen without a 64-bit GPR");
            CHECK(asm_text && asm_len > 0,
                  "S/370 i64 constant store output should be non-empty");
            if (asm_text) {
                check_contains(asm_text, "=F'287454020'",
                               "S/370 i64 constant high word should be emitted");
                check_contains(asm_text, "=F'1432778632'",
                               "S/370 i64 constant low word should be emitted");
                free(asm_text);
            }
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_hlasm_control_text_is_uppercase(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
    if (!ctx) return;

    anvil_module_t *mod = NULL;
    anvil_func_t *fn = build_iadd_func(ctx, &mod, "uppercase_hlasm",
                                       "mixed_case_entry", anvil_type_i64(ctx));
    if (fn) {
        char *asm_text = NULL;
        size_t asm_len = 0;
        CHECK(anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK,
              "uppercase HLASM module should codegen");
        CHECK(asm_text && asm_len > 0,
              "uppercase HLASM output should be non-empty");
        if (asm_text) {
            CHECK(!hlasm_has_lowercase_outside_literals(asm_text),
                  "HLASM control text should be uppercase outside quoted literals");
            check_contains(asm_text, "ENTRY MIX@",
                           "a name longer than an OBJ external keeps a prefix and a hash");
            check_contains(asm_text, "ALIAS C'mixed_case_entry'",
                           "a renamed external carries its source spelling as an ALIAS");
            free(asm_text);
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_fp_format_selection_is_target_honest(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
    if (!ctx) return;

    CHECK(anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754) == ANVIL_OK,
          "z/Architecture should allow IEEE floating point");
    anvil_module_t *mod = anvil_module_create(ctx, "zarch_fp");
    CHECK(mod != NULL, "FP module should be created");
    if (mod) {
        anvil_type_t *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = { f64, f64 };
        anvil_type_t *fn_type = anvil_type_func(ctx, f64, params, 2, false);
        anvil_func_t *fn = anvil_func_create(mod, "z_fadd", fn_type,
                                             ANVIL_LINK_EXTERNAL);
        CHECK(fn != NULL, "FP function should be created");
        if (fn) {
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *a = anvil_func_get_param(fn, 0);
            anvil_value_t *b = anvil_func_get_param(fn, 1);
            anvil_value_t *sum = anvil_build_fadd(ctx, a, b, "sum");
            anvil_build_ret(ctx, sum);

            char *asm_text = NULL;
            size_t asm_len = 0;
            CHECK(anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK,
                  "z/Architecture IEEE FP module should codegen");
            CHECK(asm_text && asm_len > 0, "FP module output should be non-empty");
            if (asm_text) {
                check_contains(asm_text, "ADBR",
                               "z/Architecture IEEE f64 add should use ADBR");
                free(asm_text);
            }
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);

    ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return;
    CHECK(anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754) == ANVIL_ERR_INVALID_ARG,
          "S/370 must reject IEEE floating point selection");
    anvil_ctx_destroy(ctx);

    /* S/390 binary floating point arrived with the G5. */
    ctx = new_mainframe_ctx(ANVIL_ARCH_S390);
    if (!ctx) return;
    CHECK(anvil_ctx_set_cpu(ctx, ANVIL_CPU_S390_G4) == ANVIL_OK, "S/390 G4 should be selectable");
    CHECK(anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754) == ANVIL_ERR_INVALID_ARG,
          "S/390 G4 has no BFP, so IEEE must be rejected");
    CHECK(anvil_ctx_set_cpu(ctx, ANVIL_CPU_S390_G5) == ANVIL_OK &&
          anvil_ctx_set_fp_format(ctx, ANVIL_FP_IEEE754) == ANVIL_OK, "S/390 G5 offers IEEE");
    CHECK(anvil_ctx_set_cpu(ctx, ANVIL_CPU_S390_G4) == ANVIL_ERR_INVALID_ARG && anvil_ctx_get_cpu(ctx) == ANVIL_CPU_S390_G5,
          "switching to a BFP-less CPU under IEEE must be refused and keep the model");
    anvil_ctx_destroy(ctx);
}

static void test_mainframe_frame_allocation_separates_nested_calls(void)
{
    struct {
        anvil_mainframe_variant_t variant;
        uint16_t ptr_bits;
        uint16_t slot_bytes;
        int local_offset;
        const char *name;
        int frame_bytes; /* the whole frame, 0 where only its bounds are checked */
    } cases[] = {
        { ANVIL_MAINFRAME_VARIANT_S390, 32, 512, 88, "frame32", 0 },
        { ANVIL_MAINFRAME_VARIANT_ZARCH, 64, 1024, 160, "frame64", 0 },
        /* The descriptor's stack alignment, 8, rounds the frame: 160 bytes
         * of save area and a 1028-byte local end 4 past a multiple of 8,
         * rounded to 1192 (to 1200 by 16, left at 1188 by 1). */
        { ANVIL_MAINFRAME_VARIANT_ZARCH, 64, 1028, 160, "frame64_8", 1192 },
    };

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_mir_func_t *mir = anvil_mir_func_create(cases[c].name);
        CHECK(mir != NULL, "mainframe frame-layout MIR should be created");
        if (!mir) continue;

        anvil_mir_vreg_t addr = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_GPR, cases[c].ptr_bits);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_GPR, 32);
        int slot = anvil_mir_add_frame_slot(mir, cases[c].slot_bytes, 8);
        anvil_mir_vreg_t store_uses[] = { value, addr };
        CHECK(slot >= 0 && anvil_mir_add_frame_addr(mir, addr, slot),
              "mainframe local frame address should be represented");
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 7),
              "mainframe local frame test should define its value");
        /* Volatile: a store into a frame slot nothing reads would go. */
        const anvil_memory_access_t observed = { .is_volatile = true };
        size_t store_index = anvil_mir_num_instrs(mir);
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE,
                                  ANVIL_MIR_NO_VREG, store_uses, 2) &&
              anvil_mir_annotate_memory(mir, store_index, &observed),
              "mainframe local frame test should store into its frame");
        CHECK(anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0,
                                 "nested_callee", ANVIL_CC_MVS, false, 0),
              "mainframe frame test should contain a nested call");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "mainframe frame test should terminate");
        CHECK(anvil_mainframe_regalloc_mir(mir, cases[c].variant),
              "mainframe frame-layout MIR should allocate");

        char *asm_text = NULL;
        size_t asm_len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, cases[c].variant,
                                       &asm_text, &asm_len),
              "mainframe frame-layout MIR should emit");
        if (asm_text) {
            int frame_size = hlasm_dynamic_frame_size(asm_text);
            int slot_bytes = cases[c].slot_bytes;
            char prologue[64];
            char local[64];
            snprintf(prologue, sizeof(prologue),
                     "LA    R2,%d(,R13)", frame_size);
            snprintf(local, sizeof(local), ",%d(,R11)", cases[c].local_offset);
            CHECK(frame_size >= cases[c].local_offset + slot_bytes,
                  "allocated mainframe frame must contain the complete local slot");
            CHECK(frame_size > cases[c].local_offset,
                  "next callee save area must begin after current-frame locals");
            CHECK(!cases[c].frame_bytes || frame_size == cases[c].frame_bytes,
                  "the frame rounds to the descriptor's stack alignment");
            check_contains(asm_text, prologue,
                           "prologue must advance R13 by the complete dynamic frame size");
            check_contains(asm_text, local,
                           "locals must use the stable current-frame base R11");
            CHECK(strstr(asm_text, "LGR   R11,R1\n") == NULL &&
                  strstr(asm_text, "LR    R11,R1\n") == NULL,
                  "prologue must not overwrite the frame base with the parameter list");
            free(asm_text);
        }
        anvil_mir_func_destroy(mir);
    }
}

/* Whether `text` loads a parameter address with the line holding `entry`
 * (its operand: "L     Rn,4092(,R1)") and compares with the word Rn
 * addresses ("C     Rx,0(,Rn)"). */
static bool far_entry_compared(const char *text, const char *entry)
{
    const char *at = text ? strstr(text, entry) : NULL;
    const char *line = at;
    while (line && line > text && line[-1] != '\n')
        line--;
    char mnemonic[8], reg[8], compare[32];
    if (!line || sscanf(line, " %7s %7[^,]", mnemonic, reg) != 2 || (strcmp(mnemonic, "L") && strcmp(mnemonic, "LG")))
        return false;
    snprintf(compare, sizeof(compare), ",0(,%s)\n", reg);
    for (const char *c = strstr(text, "         C     R"); c; c = strstr(c + 1, "         C     R")) {
        const char *end = strchr(c, '\n');
        const char *operand = strstr(c, compare);
        if (operand && end && operand < end + 1)
            return true;
    }
    return false;
}

/* A parameter-list entry the load's displacement reaches is addressed
 * directly from R1, one past it indexed by R14: L takes 12 bits on every
 * model (S/390 code on a z990 too), LG 12 on the z900 and 20, signed, with
 * the long-displacement facility (z990), never printed past what HLASM
 * encodes.  4092 is the last word S/390's L reaches.  Read alone (the entry's
 * address loaded into R14) and read in place by a compare (the address
 * in the argument's own register, systemz_fold_load) with the first
 * entry, which a path keeps beyond it and so is read alone. */
static void test_mainframe_far_parameter_entry(void)
{
    static const struct {
        anvil_mainframe_variant_t variant;
        anvil_cpu_model_t cpu; /* 0: the variant's default */
        int64_t entry;
        bool direct;
    } cases[] = {
        {ANVIL_MAINFRAME_VARIANT_S390, 0, 4092, true},
        {ANVIL_MAINFRAME_VARIANT_S390, 0, 4096, false},
        {ANVIL_MAINFRAME_VARIANT_S390, ANVIL_CPU_ZARCH_Z990, 4096, false},
        {ANVIL_MAINFRAME_VARIANT_ZARCH, ANVIL_CPU_ZARCH_Z900, 4096, false},
        {ANVIL_MAINFRAME_VARIANT_ZARCH, ANVIL_CPU_ZARCH_Z990, 4096, true},
        {ANVIL_MAINFRAME_VARIANT_ZARCH, ANVIL_CPU_ZARCH_Z990, 524280, true},
        {ANVIL_MAINFRAME_VARIANT_ZARCH, ANVIL_CPU_ZARCH_Z990, 524288, false},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        for (int folded = 0; folded < 2; folded++) {
            anvil_mir_func_t *mir = anvil_mir_func_create("farparm");
            anvil_mir_block_t entry = mir ? anvil_mir_current_block(mir) : ANVIL_MIR_NO_BLOCK;
            anvil_mir_block_t equal = mir && folded ? anvil_mir_add_block(mir, "equal") : ANVIL_MIR_NO_BLOCK;
            anvil_mir_block_t other = mir && folded ? anvil_mir_add_block(mir, "other") : ANVIL_MIR_NO_BLOCK;
            anvil_mir_vreg_t value = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
            anvil_mir_vreg_t near = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32) : ANVIL_MIR_NO_VREG;
            anvil_mir_vreg_t set = mir ? anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8) : ANVIL_MIR_NO_VREG;
            anvil_mir_vreg_t compared[2] = {near, value};
            bool built = value != ANVIL_MIR_NO_VREG && near != ANVIL_MIR_NO_VREG && set != ANVIL_MIR_NO_VREG && anvil_mir_set_current_block(mir, entry) &&
                         anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, cases[c].entry);
            if (built && folded) {
                built = anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, near, 0) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_EQ, set, compared, 2) &&
                        anvil_mir_add_cond_branch(mir, set, equal, other) && anvil_mir_set_current_block(mir, equal) &&
                        anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &near, 1) &&
                        anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(mir, other);
            } else if (built) {
                built = anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &value, 1);
            }
            built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
            anvil_cpu_features_t features = cases[c].cpu ? anvil_cpu_model_features(cases[c].cpu) : 0;
            char *text = NULL;
            size_t len = 0;
            bool emitted = built && (cases[c].cpu ? anvil_mainframe_regalloc_mir_features(mir, cases[c].variant, features) &&
                                                        anvil_mainframe_emit_mir_features(mir, cases[c].variant, features, &text, &len)
                                                  : anvil_mainframe_regalloc_mir(mir, cases[c].variant) &&
                                                        anvil_mainframe_emit_mir(mir, cases[c].variant, &text, &len));
            char direct[32];
            snprintf(direct, sizeof(direct), ",%lld(,R1)", (long long)cases[c].entry);
            bool printed_direct = text && strstr(text, direct), indexed = text && strstr(text, ",0(R14,R1)");
            /* The compare reads the argument through the address loaded
             * into its register: C Rx,0(,Rn) after L(G) Rn,<entry>. */
            bool read_in_place = !folded || far_entry_compared(text, cases[c].direct ? direct : ",0(R14,R1)");
            char message[160];
            snprintf(message, sizeof(message), "parameter-list entry case %zu%s: %s", c, folded ? " (read in place)" : "",
                     cases[c].direct ? "addressed from R1" : "indexed by R14");
            CHECK(emitted && (cases[c].direct ? printed_direct && !indexed : indexed && !printed_direct) && read_in_place, message);
            if (failures && text)
                fprintf(stderr, "%s\n", text);
            free(text);
            anvil_mir_func_destroy(mir);
        }
    }
}

static void test_mainframe_materializes_call_values_before_bundle(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return;
    anvil_module_t *mod = anvil_module_create(ctx, "call_bundle_constants");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *callee_params[] = { i32, i32 };
    anvil_func_t *callee = anvil_func_declare(mod, "callee",
        anvil_type_func(ctx, i32, callee_params, 2, false));
    anvil_func_t *caller = anvil_func_create(mod, "caller",
        anvil_type_func(ctx, i32, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    CHECK(callee && caller, "mainframe call-bundle source functions should build");
    if (callee && caller) {
        anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
        anvil_value_t *args[] = {
            anvil_const_i32(ctx, 11), anvil_const_i32(ctx, 22)
        };
        anvil_value_t *result = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 2,
                                 "result", &result);
        CHECK(result && anvil_build_ret(ctx, result),
              "mainframe constant-argument call should build");
        anvil_mir_func_t *mir = anvil_mainframe_lower_func_to_mir(
            caller, ANVIL_MAINFRAME_VARIANT_S370);
        CHECK(mir != NULL, "mainframe constant-argument call should lower");
        bool contiguous = false;
        if (mir) for (size_t i = 2; i < anvil_mir_num_instrs(mir); i++) {
            anvil_mir_instr_info_t a, b, call;
            if (anvil_mir_get_instr_info(mir, i - 2, &a) &&
                anvil_mir_get_instr_info(mir, i - 1, &b) &&
                anvil_mir_get_instr_info(mir, i, &call) &&
                a.op == ANVIL_MIR_OP_CALL_STACK_ARG && a.imm == 0 &&
                b.op == ANVIL_MIR_OP_CALL_STACK_ARG && b.imm == 1 &&
                call.op == ANVIL_MIR_OP_CALL) contiguous = true;
        }
        CHECK(contiguous,
              "all argument values must materialize before the contiguous call bundle");
        CHECK(mir && anvil_mainframe_regalloc_mir(
                         mir, ANVIL_MAINFRAME_VARIANT_S370),
              "constant-argument S370 call bundle should legalize and allocate");
        anvil_mir_func_destroy(mir);
    }
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_mainframe_fp_parameters_use_gpr_address_scratch(void)
{
    anvil_mainframe_variant_t variants[] = {
        ANVIL_MAINFRAME_VARIANT_S390,
        ANVIL_MAINFRAME_VARIANT_ZARCH,
    };
    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("fp_param_address");
        CHECK(mir != NULL, "mainframe FP parameter MIR should be created");
        if (!mir) continue;
        anvil_mir_vreg_t fp = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t ret_uses[] = { fp };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG,
                                      fp, 0),
              "mainframe FP parameter should use an incoming stack pseudo");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, ret_uses, 1),
              "mainframe FP parameter MIR should terminate");
        CHECK(anvil_mainframe_regalloc_mir(mir, variants[v]),
              "mainframe FP parameter MIR should allocate");

        char *asm_text = NULL;
        size_t asm_len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, variants[v], &asm_text, &asm_len),
              "mainframe FP parameter MIR should emit");
        if (asm_text) {
            check_contains(asm_text,
                variants[v] == ANVIL_MAINFRAME_VARIANT_ZARCH
                    ? "LG    R14,0(,R1)" : "L     R14,0(,R1)",
                "FP parameter pointer must be loaded into GPR scratch R14");
            CHECK(strstr(asm_text, "(,R0)") == NULL,
                  "generated HLASM must never use R0 as a base register");
            check_contains(asm_text, "LD    F",
                           "f64 parameter value should be loaded into its FPR");
            CHECK(strstr(asm_text, "(,F") == NULL,
                  "generated HLASM must never use an FPR as an address register");
            free(asm_text);
        }
        anvil_mir_func_destroy(mir);
    }
}

static void test_s390_call_bundles_layout_f64_and_mark_each_call(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("call_bundles_32");
    CHECK(mir != NULL, "S/390 call-bundle MIR should be created");
    if (!mir) return;

    anvil_mir_vreg_t f0 = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_vreg_t f1 = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_vreg_t f2 = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_vreg_t arg0[] = { f0 };
    anvil_mir_vreg_t arg1[] = { f1 };
    anvil_mir_vreg_t arg2[] = { f2 };
    CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, f0, 0),
          "first f64 call value should be defined");
    CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, f1, 0),
          "second f64 call value should be defined");
    CHECK(anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG,
                                       ANVIL_MIR_NO_VREG, arg0, 1, 0),
          "first call should contain argument zero");
    CHECK(anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG,
                                       ANVIL_MIR_NO_VREG, arg1, 1, 1),
          "first call should contain argument one");
    CHECK(anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee_two",
                             ANVIL_CC_MVS, false, 0),
          "first call should terminate its argument bundle");
    CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, f2, 0),
          "second call f64 value should be defined after the first call");
    CHECK(anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG,
                                       ANVIL_MIR_NO_VREG, arg2, 1, 0),
          "second call should contain one argument");
    CHECK(anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee_one",
                             ANVIL_CC_MVS, false, 0),
          "second call should terminate its argument bundle");
    CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, NULL, 0),
          "S/390 call-bundle MIR should terminate");
    CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S390),
          "S/390 call-bundle MIR should allocate");

    char *asm_text = NULL;
    size_t asm_len = 0;
    CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                   &asm_text, &asm_len),
          "S/390 call-bundle MIR should emit");
    if (asm_text) {
        int offsets[3] = { -1, -1, -1 };
        size_t stores = hlasm_store_offsets(asm_text, "STD", offsets, 3);
        CHECK(stores == 3, "both S/390 call bundles should store all f64 values");
        CHECK(stores == 3 && offsets[1] >= offsets[0] + 8,
              "two f64 values in one 32-bit call bundle must not overlap");
        CHECK(stores == 3 && offsets[2] == offsets[0],
              "a later call may safely reuse the outgoing value area");
        CHECK(count_occurrences(asm_text, "O     R0,=X'80000000'") == 2,
              "the last-parameter marker must be emitted once per nonempty call");
        for (size_t i = 0; i < stores; i++) {
            char stable_store[48];
            snprintf(stable_store, sizeof(stable_store),
                     ",%d(,R11)", offsets[i]);
            check_contains(asm_text, stable_store,
                           "outgoing call data must use stable frame base R11");
        }
        free(asm_text);
    }
    anvil_mir_func_destroy(mir);
}

static void test_zarch_spilled_call_arguments_preserve_bundle(void)
{
    /* Half the arguments are constants, which the allocator gives up first
     * (recomputed, not reloaded): the other half alone outnumbers the
     * registers, so real reloads happen too. */
    enum { ARG_COUNT = 24 };
    anvil_mir_func_t *mir = anvil_mir_func_create("zarch_spilled_call_bundle");
    CHECK(mir != NULL, "z/Architecture spilled-call MIR should be created");
    if (!mir) return;

    anvil_mir_vreg_t args[ARG_COUNT];
    bool built = true;
    for (size_t i = 0; i < ARG_COUNT; i++) {
        args[i] = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
        built = built && args[i] != ANVIL_MIR_NO_VREG;
        if (i % 2 == 0)
        {
            built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, args[i], (int64_t)(i + 1));
        }
        else
        {
            anvil_mir_vreg_t uses[] = { args[i - 1], args[i - 1] };
            built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, args[i], uses, 2);
        }
    }
    for (size_t i = 0; i < ARG_COUNT; i++) {
        built = built && anvil_mir_add_instr_imm_uses(
            mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG,
            &args[i], 1, (int64_t)i);
    }
    built = built && anvil_mir_add_call(
        mir, ANVIL_MIR_NO_VREG, NULL, 0, "spill_target",
        ANVIL_CC_MVS, false, 0) &&
        anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                            ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(built, "z/Architecture high-pressure call bundle should build");

    CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH),
          "spill reloads interleaved with call arguments must remain legal");
    CHECK(anvil_mir_num_spills(mir) >= ARG_COUNT - 9,
          "simultaneously-live arguments must exercise real spilling");

    bool in_bundle = false;
    bool saw_interleaved_reload = false;
    bool saw_interleaved_constant = false;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        CHECK(anvil_mir_get_instr_info(mir, i, &info),
              "materialized z/Architecture MIR should remain inspectable");
        if (!anvil_mir_get_instr_info(mir, i, &info)) break;
        if (info.op == ANVIL_MIR_OP_CALL_STACK_ARG) in_bundle = true;
        else if (in_bundle && info.op == ANVIL_MIR_OP_SPILL_LOAD)
            saw_interleaved_reload = true;
        else if (in_bundle && info.op == ANVIL_MIR_OP_MOV && info.has_imm)
            saw_interleaved_constant = true;
        else if (in_bundle && info.op == ANVIL_MIR_OP_CALL)
            in_bundle = false;
    }
    CHECK(saw_interleaved_reload,
          "regression must contain a spill reload inside the logical call bundle");
    CHECK(saw_interleaved_constant,
          "regression must contain a rematerialized constant inside the logical call bundle");

    char legal_error[192] = { 0 };
    CHECK(anvil_mainframe_verify_mir_legal(
              mir, ANVIL_MAINFRAME_VARIANT_ZARCH,
              legal_error, sizeof(legal_error)),
          "post-allocation spilled call bundle should pass mainframe legality");
    char *asm_text = NULL;
    size_t asm_len = 0;
    CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH,
                                   &asm_text, &asm_len),
          "post-allocation spilled call bundle should emit HLASM");
    CHECK(asm_text &&
          count_occurrences(asm_text, "         LA    R0,") == ARG_COUNT,
          "every spilled or resident argument must reach the outgoing value area");
    CHECK(asm_text &&
          count_occurrences(asm_text, "         OIHH  R0,32768") == 1,
          "the logical bundle must retain exactly one final-argument marker");
    free(asm_text);
    anvil_mir_func_destroy(mir);
}

static void test_mainframe_rejects_malformed_call_bundle(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("bad_call_bundle");
    CHECK(mir != NULL, "malformed mainframe call-bundle MIR should be created");
    if (!mir) return;
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(
        mir, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t uses[] = { value };
    CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, value, 1),
          "malformed bundle test value should be defined");
    CHECK(anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG,
                                       ANVIL_MIR_NO_VREG, uses, 1, 1),
          "generic MIR should represent a malformed first argument index");
    CHECK(anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "callee",
                             ANVIL_CC_MVS, false, 0),
          "malformed bundle should still have a call");
    CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, NULL, 0),
          "malformed bundle MIR should terminate");
    char error[160] = { 0 };
    CHECK(!anvil_mainframe_verify_mir_legal(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                            error, sizeof(error)),
          "mainframe legalizer must reject a malformed call bundle");
    CHECK(strstr(error, "malformed call argument bundle") != NULL,
          "malformed mainframe call bundle should produce a precise diagnostic");
    CHECK(!anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S390),
          "mainframe allocation pipeline must not admit a malformed call bundle");
    char *asm_text = NULL;
    size_t asm_len = 0;
    CHECK(!anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                    &asm_text, &asm_len),
          "mainframe emitter must reject a structurally malformed call bundle");
    free(asm_text);
    anvil_mir_func_destroy(mir);
}

static void test_mainframe_dynamic_alloca_updates_stack_chain(void)
{
    struct {
        anvil_mainframe_variant_t variant;
        uint16_t bits;
        const char *multiply;
        const char *align;
        const char *backchain;
        const char *advance;
    } cases[] = {
        { ANVIL_MAINFRAME_VARIANT_S370, 32, "M     R0,=F'24'",
          "SRL   R1,4", "ST    R11,4(,R1)", "LR    R13,R1" },
        { ANVIL_MAINFRAME_VARIANT_S370_XA, 32, "M     R0,=F'24'",
          "SRL   R1,4", "ST    R11,4(,R1)", "LR    R13,R1" },
        { ANVIL_MAINFRAME_VARIANT_S390, 32, "M     R0,=F'24'",
          "SRL   R1,4", "ST    R11,4(,R1)", "LR    R13,R1" },
        /* The default z900 predates MSGFI (general-instructions extension). */
        { ANVIL_MAINFRAME_VARIANT_ZARCH, 64, "MSG   R0,=FD'24'",
          "NILL  R", "STG   R11,8(,R1)", "LGR   R13,R1" },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("dynamic_alloca");
        anvil_mir_vreg_t count = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_GPR, cases[c].bits);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_GPR, cases[c].bits);
        anvil_mir_vreg_t uses[] = { count };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, count, 7),
              "dynamic alloca count should be defined");
        CHECK(anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_DYN_ALLOCA,
                                           address, uses, 1, 24),
              "dynamic alloca should retain its element size");
        CHECK(anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "nested",
                                 ANVIL_CC_MVS, false, 0),
              "dynamic alloca regression should include a nested call");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "dynamic alloca MIR should terminate");
        CHECK(anvil_mainframe_regalloc_mir(mir, cases[c].variant),
              "dynamic alloca MIR should allocate on every mainframe variant");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, cases[c].variant, &text, &len),
              "dynamic alloca should emit on every mainframe variant");
        if (text) {
            check_contains(text, cases[c].multiply,
                           "dynamic alloca must multiply count by element size");
            check_contains(text, cases[c].align,
                           "dynamic alloca result/top must be aligned to 16 bytes");
            check_contains(text, cases[c].backchain,
                           "dynamic alloca must install a valid stack backchain");
            check_contains(text, cases[c].advance,
                           "dynamic alloca must advance the live R13 stack top");
            CHECK(strstr(text, "LA    R2,88(,R11)") == NULL,
                  "dynamic alloca must not collapse to the old fixed-address stub");
            free(text);
        }
        if (cases[c].variant == ANVIL_MAINFRAME_VARIANT_ZARCH) {
            /* A z10 has the general-instructions extension. */
            char *z10 = NULL;
            size_t z10_len = 0;
            CHECK(anvil_mainframe_emit_mir_features(mir, cases[c].variant,
                                                    anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z10),
                                                    &z10, &z10_len),
                  "dynamic alloca should emit for a z10");
            check_contains(z10, "MSGFI R0,24", "a z10 multiplies by the element size with MSGFI");
            free(z10);
        }
        anvil_mir_func_destroy(mir);
    }
}

static void test_mainframe_narrow_loads_extend_exactly(void)
{
    anvil_mainframe_variant_t variants[] = {
        ANVIL_MAINFRAME_VARIANT_S370, ANVIL_MAINFRAME_VARIANT_S370_XA,
        ANVIL_MAINFRAME_VARIANT_S390, ANVIL_MAINFRAME_VARIANT_ZARCH,
    };
    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        bool wide = variants[v] == ANVIL_MAINFRAME_VARIANT_ZARCH;
        anvil_mir_func_t *mir = anvil_mir_func_create("narrow_loads");
        anvil_mir_vreg_t addr = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_GPR, wide ? 64 : 32);
        anvil_mir_vreg_t i8 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, 8, true);
        anvil_mir_vreg_t u8 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, 8, false);
        anvil_mir_vreg_t i16 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, 16, true);
        anvil_mir_vreg_t u16 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, 16, false);
        anvil_mir_vreg_t address_use[] = { addr };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, addr, 1024),
              "narrow-load address should be defined");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, i8, address_use, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, u8, address_use, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, i16, address_use, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, u16, address_use, 1),
              "all signed/unsigned narrow loads should be represented");
        /* Readers of the whole register (an unread value need not be
         * extended at all). */
        anvil_mir_vreg_t loaded[] = { i8, u8, i16, u16 };
        for (size_t k = 0; k < 4; k++)
            CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &loaded[k], 1), "narrow loads should be kept alive");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "narrow-load MIR should terminate");
        CHECK(anvil_mainframe_regalloc_mir(mir, variants[v]),
              "narrow-load MIR should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, variants[v], &text, &len),
              "narrow loads should emit");
        if (text) {
            /* z/Architecture (here without the long-displacement facility)
             * loads u8, i16 and u16 extended to 64 bits (LLGC, LGH, LLGH);
             * the signed byte is inserted and extended (LGB needs the
             * facility). */
            CHECK(count_occurrences(text, "IC    R") == (wide ? 1 : 2),
                  "i8/u8 loads should use exactly the byte inserts needed");
            check_contains(text, "SLL   R", "signed i8 load must shift for sign extension");
            check_contains(text, "SRA   R", "signed i8 load must arithmetically extend");
            CHECK(count_occurrences(text, "LH    R") == (wide ? 0 : 2),
                  "i16/u16 loads should use exactly the halfword loads needed");
            if (wide) {
                check_contains(text, "LGFR  R", "signed narrow z/Arch load must normalize all 64 bits");
                check_contains(text, "LLGC  R", "unsigned byte z/Arch load extends in the load");
                check_contains(text, "LGH   R", "signed halfword z/Arch load extends in the load");
                check_contains(text, "LLGH  R", "unsigned halfword z/Arch load extends in the load");
                CHECK(!strstr(text, "LGB"), "LGB needs the long-displacement facility");
            } else {
                check_contains(text, "=X'0000FFFF'", "unsigned i16 load must clear sign-extended bits");
            }
            free(text);
        }
        anvil_mir_func_destroy(mir);
    }
}

static uint64_t restoring_udiv_model(uint64_t dividend, uint64_t divisor,
                                     unsigned bits, uint64_t *remainder)
{
    uint64_t mask = bits == 64 ? UINT64_MAX : ((UINT64_C(1) << bits) - 1);
    uint64_t quotient = dividend & mask;
    uint64_t rem = 0;
    for (unsigned i = 0; i < bits; i++) {
        bool carry = ((rem >> (bits - 1)) & 1u) != 0;
        uint64_t input = (quotient >> (bits - 1)) & 1u;
        rem = ((rem << 1) | input) & mask;
        quotient = (quotient << 1) & mask;
        if (carry || rem >= divisor) {
            rem = (rem - divisor) & mask;
            quotient |= 1;
        }
    }
    if (remainder) *remainder = rem;
    return quotient;
}

static void check_restoring_division_oracle(unsigned bits)
{
    uint64_t mask = bits == 64 ? UINT64_MAX : UINT32_MAX;
    uint64_t divisors[] = {
        (UINT64_C(1) << (bits - 1)) + 1,
        mask,
        (UINT64_C(1) << (bits - 2)) + 3,
        3,
    };
    uint64_t dividends[] = { 0, 1, mask, mask - 1,
                             (UINT64_C(1) << (bits - 1)),
                             (UINT64_C(1) << (bits - 1)) + 1 };
    for (size_t d = 0; d < sizeof(divisors) / sizeof(divisors[0]); d++) {
        for (size_t n = 0; n < sizeof(dividends) / sizeof(dividends[0]); n++) {
            uint64_t rem = 0;
            uint64_t q = restoring_udiv_model(
                dividends[n], divisors[d], bits, &rem);
            CHECK(q == dividends[n] / divisors[d] &&
                  rem == dividends[n] % divisors[d],
                  "restoring unsigned division must match host / and % at boundaries");
        }
    }
    uint64_t state = UINT64_C(0x9e3779b97f4a7c15);
    for (unsigned i = 0; i < 1000; i++) {
        state = state * UINT64_C(6364136223846793005) + 1;
        uint64_t dividend = state & mask;
        state = state * UINT64_C(6364136223846793005) + 1;
        uint64_t divisor = (state & mask) | 1;
        uint64_t rem = 0;
        uint64_t q = restoring_udiv_model(dividend, divisor, bits, &rem);
        CHECK(q == dividend / divisor && rem == dividend % divisor,
              "restoring unsigned division must pass deterministic differential cases");
    }
}

static void test_mainframe_unsigned_divmod_and_not64_are_real(void)
{
    anvil_mainframe_variant_t variants[] = {
        ANVIL_MAINFRAME_VARIANT_S370, ANVIL_MAINFRAME_VARIANT_S370_XA,
        ANVIL_MAINFRAME_VARIANT_S390, ANVIL_MAINFRAME_VARIANT_ZARCH,
    };
    CHECK(UINT32_MAX / 2u == 2147483647u && UINT32_MAX % 2u == 1u,
          "unsigned 32-bit boundary reference must be exact");
    CHECK(UINT64_MAX / UINT64_C(3) == UINT64_C(6148914691236517205) &&
          UINT64_MAX % UINT64_C(3) == 0,
          "unsigned 64-bit boundary reference must be exact");
    check_restoring_division_oracle(32);
    check_restoring_division_oracle(64);
    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        bool wide = variants[v] == ANVIL_MAINFRAME_VARIANT_ZARCH;
        uint16_t bits = wide ? 64 : 32;
        anvil_mir_func_t *mir = anvil_mir_func_create("unsigned_divmod");
        anvil_mir_vreg_t lhs = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, bits, false);
        anvil_mir_vreg_t rhs = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, bits, false);
        anvil_mir_vreg_t quot = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, bits, false);
        anvil_mir_vreg_t rem = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, bits, false);
        anvil_mir_vreg_t inv = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, bits, false);
        anvil_mir_vreg_t operands[] = { lhs, rhs };
        anvil_mir_vreg_t unary[] = { lhs };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, lhs, -1) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, rhs, wide ? 3 : 2),
              "unsigned division boundary operands should be defined");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_UDIV, quot, operands, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_UMOD, rem, operands, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_NOT, inv, unary, 1),
              "unsigned div/mod and NOT should be represented");
        /* Read by nothing else: kept so that the NOT prints. */
        anvil_mir_vreg_t kept[] = { inv };
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 1), "NOT result should be kept alive");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "unsigned arithmetic MIR should terminate");
        CHECK(anvil_mainframe_regalloc_mir(mir, variants[v]),
              "unsigned arithmetic MIR should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, variants[v], &text, &len),
              "unsigned arithmetic should emit");
        if (text) {
            /* z/Architecture divides logically (DLGR); the earlier
             * models compare without a sign bit in their bit loop. */
            check_contains(text, wide ? "DLGR  R0," : "CLR   R0,",
                           "unsigned division must divide or compare without a sign bit");
            CHECK(strstr(text, wide ? "DSGR  R0," : "DR    R0,") == NULL,
                  "unsigned division/modulo must never use signed divide");
            check_contains(text, wide ? "=X'FFFFFFFFFFFFFFFF'" : "=X'FFFFFFFF'",
                           "NOT must invert the full target integer width");
            free(text);
        }
        anvil_mir_func_destroy(mir);
    }
}

static uint64_t legacy_hfp_from_u32(uint32_t magnitude, bool negative)
{
    return (negative ? UINT64_C(0x8000000000000000) : 0) |
           UINT64_C(0x4e00000000000000) | magnitude;
}

static int32_t legacy_hfp_trunc_i32(uint64_t bits)
{
    unsigned exponent = (unsigned)((bits >> 56) & 0x7f);
    uint64_t fraction = bits & UINT64_C(0x00ffffffffffffff);
    int shift = 312 - (int)(4 * exponent);
    uint32_t magnitude = shift >= 56 ? 0
        : shift >= 0 ? (uint32_t)(fraction >> shift)
                     : (uint32_t)(fraction << -shift);
    return (bits >> 63) ? (int32_t)(0u - magnitude) : (int32_t)magnitude;
}

static void test_mainframe_numeric_conversions_use_target_isa(void)
{
    struct {
        anvil_mainframe_variant_t variant;
        uint16_t int_bits;
        const char *sitofp;
        const char *fptosi;
        const char *fpext;
        const char *fptrunc;
        /* The f32 +Inf, f32 -Inf and f64 NaN constants: a MIR immediate
           holds the target format's image, which the lowering makes
           (anvil_fp_format_bits: HFP has neither, so they are its largest
           magnitudes, printer_data_regression); BFP keeps the IEEE image.
           The printer loads the image as its literal's whole operand. */
        int64_t pos_inf_image;
        int64_t neg_inf_image;
        int64_t nan_image;
        const char *pos_inf;
        const char *neg_inf;
        const char *nan;
    } cases[] = {
        /* Assembler XF spells LEDR by its S/370 name. */
        { ANVIL_MAINFRAME_VARIANT_S370, 32, "=X'4E000000'", "=F'312'", "SDR ", "LRER", 0x7fffffff, 0xffffffff, INT64_MAX,
          "=X'7FFFFFFF'\n", "=X'FFFFFFFF'\n", "=X'7FFFFFFFFFFFFFFF'\n" },
        { ANVIL_MAINFRAME_VARIANT_S370_XA, 32, "=X'4E000000'", "=F'312'", "SDR ", "LEDR", 0x7fffffff, 0xffffffff, INT64_MAX,
          "=X'7FFFFFFF'\n", "=X'FFFFFFFF'\n", "=X'7FFFFFFFFFFFFFFF'\n" },
        { ANVIL_MAINFRAME_VARIANT_S390, 32, "CEFR", "CFDR", "LDER", "LEDR", 0x7fffffff, 0xffffffff, INT64_MAX,
          "=X'7FFFFFFF'\n", "=X'FFFFFFFF'\n", "=X'7FFFFFFFFFFFFFFF'\n" },
        { ANVIL_MAINFRAME_VARIANT_ZARCH, 64, "CEGBR", "CGDBR", "LDEBR", "LEDBR", 0x7f800000, 0xff800000, INT64_C(0x7ff8000000000001),
          "=X'7F800000'\n", "=X'FF800000'\n", "=X'7FF8000000000001'\n" },
    };
    /* These values exercise both integer precision cliffs and the FP poison
       domain routed to the helpers (NaN/Inf/out-of-range are never folded). */
    CHECK((float)UINT64_C(16777217) == (float)UINT64_C(16777216),
          "f32 boundary reference should expose round-to-nearest at 2^24+1");
    CHECK((double)UINT64_C(9007199254740993) ==
          (double)UINT64_C(9007199254740992),
          "f64 boundary reference should expose round-to-nearest at 2^53+1");
    CHECK(legacy_hfp_trunc_i32(legacy_hfp_from_u32(INT32_MAX, false)) ==
              INT32_MAX &&
          legacy_hfp_trunc_i32(legacy_hfp_from_u32(UINT32_C(0x80000000), true)) ==
              INT32_MIN &&
          (uint32_t)legacy_hfp_trunc_i32(
              legacy_hfp_from_u32(UINT32_MAX, false)) == UINT32_MAX,
          "legacy HFP software conversion must preserve signed/unsigned i32 limits");
    CHECK(legacy_hfp_trunc_i32(UINT64_C(0x4118000000000000)) == 1 &&
          legacy_hfp_trunc_i32(UINT64_C(0xc118000000000000)) == -1,
          "legacy HFP-to-integer model must truncate both signs toward zero");

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("numeric_casts");
        anvil_mir_vreg_t si = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, cases[c].int_bits, true);
        anvil_mir_vreg_t ui = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, cases[c].int_bits, false);
        anvil_mir_vreg_t f32 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 32, true);
        anvil_mir_vreg_t f64 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 64, true);
        anvil_mir_vreg_t to_f32 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 32, true);
        anvil_mir_vreg_t to_f64 = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 64, true);
        anvil_mir_vreg_t to_si = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, cases[c].int_bits, true);
        anvil_mir_vreg_t to_ui = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_GPR, cases[c].int_bits, false);
        anvil_mir_vreg_t ext = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 64, true);
        anvil_mir_vreg_t trunc = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 32, true);
        anvil_mir_vreg_t neg_inf = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 32, true);
        anvil_mir_vreg_t neg_ext = anvil_mir_add_vreg_typed(
            mir, ANVIL_MIR_REG_FPR, 64, true);
        anvil_mir_vreg_t use_neg_inf[] = { neg_inf };
        anvil_mir_vreg_t use_si[] = { si }, use_ui[] = { ui };
        anvil_mir_vreg_t use_f32[] = { f32 }, use_f64[] = { f64 };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, si,
                                      cases[c].int_bits == 64
                                          ? INT64_MIN : INT32_MIN) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, ui, -1) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, f32, cases[c].pos_inf_image) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, f64, cases[c].nan_image) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, neg_inf, cases[c].neg_inf_image),
              "numeric conversion boundary sources should be defined");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_SITOFP, to_f32, use_si, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_UITOFP, to_f64, use_ui, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_FPTOSI, to_si, use_f64, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_FPTOUI, to_ui, use_f32, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_FPEXT, ext, use_f32, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_FPTRUNC, trunc, use_f64, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_FPEXT, neg_ext, use_neg_inf, 1),
              "all numeric conversion classes should be represented");
        CHECK(anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "numeric conversion MIR should terminate");
        char error[192] = { 0 };
        CHECK(anvil_mainframe_verify_mir_legal(mir, cases[c].variant,
                                                error, sizeof(error)),
              "well-typed numeric conversions should pass the legalizer");
        CHECK(anvil_mainframe_regalloc_mir(mir, cases[c].variant),
              "numeric conversion MIR should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, cases[c].variant, &text, &len),
              "numeric conversion MIR should emit real ISA sequences");
        if (text) {
            check_contains(text, cases[c].sitofp,
                           "SITOFP must use the target's real HFP/BFP instruction");
            check_contains(text, cases[c].fptosi,
                           "FPTOSI must use a real truncating target instruction");
            check_contains(text, cases[c].fpext,
                           "FPEXT must use lengthen conversion, not a bit copy");
            check_contains(text, cases[c].fptrunc,
                           "FPTRUNC must use rounded shortening, not a bit copy");
            check_contains(text, cases[c].int_bits == 64
                                    ? "=X'8000000000000000'"
                                    : "=X'80000000'",
                           "unsigned FP-to-int must split around the signed boundary");
            check_contains(text, cases[c].pos_inf,
                           "an f32 +Inf constant must load the target's largest or IEEE image");
            check_contains(text, cases[c].neg_inf,
                           "an f32 -Inf constant must load the target's most negative or IEEE image");
            check_contains(text, cases[c].nan,
                           "an f64 NaN constant must load the target's largest or IEEE image");
            /* Without the HFP-extension facility a short value above
             * 2^31 reaches the conversion in F0 itself: it passes
             * through the temporary slot, never cleared with F0's low
             * half, and no register is copied onto itself. */
            if (cases[c].variant == ANVIL_MAINFRAME_VARIANT_S370 || cases[c].variant == ANVIL_MAINFRAME_VARIANT_S370_XA) {
                check_contains(text, "STE   F0,", "a short value in F0 must be saved before F0 is cleared");
                CHECK(strstr(text, "SDR   F0,F0\n         LER   F0,F0") == NULL, "clearing F0 must not clear the value it holds");
                CHECK(strstr(text, "LDR   F0,F0") == NULL && strstr(text, "LR    R0,R0") == NULL, "no register is copied onto itself");
            }
            CHECK(count_occurrences(text, "BALR  R14,R15") == 0,
                  "numeric conversions must not depend on unresolved helper symbols");
            CHECK(strstr(text, "requires target-specific runtime support") == NULL,
                  "numeric conversion placeholder comments must be gone");
            free(text);
        }
        anvil_mir_func_destroy(mir);
    }

    anvil_mir_func_t *bad = anvil_mir_func_create("bad_numeric_cast");
    anvil_mir_vreg_t g0 = anvil_mir_add_vreg_ex(bad, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t g1 = anvil_mir_add_vreg_ex(bad, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t bad_use[] = { g0 };
    CHECK(anvil_mir_add_instr_imm(bad, ANVIL_MIR_OP_MOV, g0, 1) &&
          anvil_mir_add_instr(bad, ANVIL_MIR_OP_SITOFP, g1, bad_use, 1) &&
          anvil_mir_add_instr(bad, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, NULL, 0),
          "malformed numeric cast should be representable by generic MIR");
    char bad_error[192] = { 0 };
    CHECK(!anvil_mainframe_verify_mir_legal(
              bad, ANVIL_MAINFRAME_VARIANT_S390, bad_error, sizeof(bad_error)) &&
          (strstr(bad_error, "invalid numeric conversion") != NULL ||
           strstr(bad_error, "invalid cast widths or classes") != NULL),
          "mainframe legalizer must reject invalid numeric cast classes");
    anvil_mir_func_destroy(bad);
}

static void test_mainframe_phi_swap_uses_parallel_copy(void)
{
    anvil_arch_t arches[] = {
        ANVIL_ARCH_S370, ANVIL_ARCH_S370_XA, ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH,
    };
    anvil_mainframe_variant_t variants[] = {
        ANVIL_MAINFRAME_VARIANT_S370, ANVIL_MAINFRAME_VARIANT_S370_XA,
        ANVIL_MAINFRAME_VARIANT_S390, ANVIL_MAINFRAME_VARIANT_ZARCH,
    };
    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(arches[v]);
        if (!ctx) continue;
        anvil_module_t *mod = anvil_module_create(ctx, "mainframe_phi_swap");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *fn = anvil_func_create(
            mod, "phi_swap", anvil_type_func(ctx, i32, params, 1, false),
            ANVIL_LINK_EXTERNAL);
        anvil_block_t *entry = anvil_func_get_entry(fn);
        anvil_block_t *header = anvil_block_create(fn, "header");
        anvil_block_t *body = anvil_block_create(fn, "body");
        anvil_block_t *exit_block = anvil_block_create(fn, "exit");
        anvil_set_insert_point(ctx, entry);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, header);
        anvil_value_t *a = anvil_build_phi(ctx, i32, "a");
        anvil_value_t *b = anvil_build_phi(ctx, i32, "b");
        anvil_phi_add_incoming(a, anvil_const_i32(ctx, 1), entry);
        anvil_phi_add_incoming(a, b, body);
        anvil_phi_add_incoming(b, anvil_const_i32(ctx, 2), entry);
        anvil_phi_add_incoming(b, a, body);
        anvil_value_t *again = anvil_build_cmp_ne(
            ctx, anvil_func_get_param(fn, 0), anvil_const_i32(ctx, 0), "again");
        anvil_build_br_cond(ctx, again, body, exit_block);
        anvil_set_insert_point(ctx, body);
        anvil_build_br(ctx, header);
        anvil_set_insert_point(ctx, exit_block);
        anvil_build_ret(ctx, anvil_build_add(ctx, a, b, "sum"));

        char source_error[256] = { 0 };
        CHECK(anvil_module_verify(mod, source_error, sizeof(source_error)),
              source_error[0] ? source_error : "PHI swap source IR should verify");
        anvil_mir_func_t *mir = anvil_mainframe_lower_func_to_mir(fn, variants[v]);
        CHECK(mir != NULL, "mainframe PHI cycle should lower on every variant");
        if (mir) {
            anvil_mir_block_t mir_body = ANVIL_MIR_NO_BLOCK;
            for (size_t bidx = 0; bidx < anvil_mir_num_blocks(mir); bidx++) {
                anvil_mir_block_info_t info;
                anvil_mir_get_block_info(mir, (anvil_mir_block_t)bidx, &info);
                /* An unconditional branch carries the PHI copies itself. */
                if (info.name && strcmp(info.name, "body") == 0) {
                    mir_body = (anvil_mir_block_t)bidx;
                }
            }
            size_t body_copies = 0;
            for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
                anvil_mir_instr_info_t info;
                anvil_mir_get_instr_info(mir, i, &info);
                if (info.block == mir_body && info.op == ANVIL_MIR_OP_COPY) {
                    body_copies++;
                }
            }
            CHECK(body_copies == 3,
                  "two-node PHI cycle must lower to save-temp plus two copies");
            CHECK(anvil_mainframe_regalloc_mir(mir, variants[v]),
                  "parallel-copy PHI cycle should survive register allocation");
            anvil_mir_func_destroy(mir);
        }
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

static void test_zarch_shared_phi_literal_dominates_each_use(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
    if (!ctx) return;

    anvil_module_t *mod = anvil_module_create(ctx, "zarch_phi_literal_dom");
    anvil_type_t *i1 = anvil_type_i1(ctx);
    anvil_type_t *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = { i1 };
    anvil_func_t *fn = anvil_func_create(
        mod, "shared_phi_literal",
        anvil_type_func(ctx, i64, params, 1u, false),
        ANVIL_LINK_EXTERNAL);
    CHECK(mod && fn, "shared-PHI-literal source function should be created");
    if (mod && fn) {
        anvil_block_t *entry = anvil_func_get_entry(fn);
        anvil_block_t *left = anvil_block_create(fn, "left");
        anvil_block_t *right = anvil_block_create(fn, "right");
        anvil_block_t *join = anvil_block_create(fn, "join");
        anvil_value_t *shared = anvil_const_i64(ctx, 0);

        anvil_set_insert_point(ctx, entry);
        CHECK(anvil_build_br_cond(ctx, anvil_func_get_param(fn, 0),
                                  left, right),
              "shared-PHI-literal entry should branch");
        anvil_set_insert_point(ctx, left);
        CHECK(anvil_build_br(ctx, join),
              "shared-PHI-literal left edge should branch to join");
        anvil_set_insert_point(ctx, right);
        CHECK(anvil_build_br(ctx, join),
              "shared-PHI-literal right edge should branch to join");
        anvil_set_insert_point(ctx, join);
        anvil_value_t *phi = anvil_build_phi(ctx, i64, "shared");
        CHECK(phi && shared && anvil_phi_add_incoming(phi, shared, left) &&
              anvil_phi_add_incoming(phi, shared, right) &&
              anvil_build_ret(ctx, phi),
              "both PHI edges should consume the same IR literal object");

        char source_error[256] = { 0 };
        CHECK(anvil_module_verify(mod, source_error, sizeof(source_error)),
              source_error[0] ? source_error
                              : "shared-PHI-literal source IR should verify");
        anvil_mir_func_t *mir = anvil_mainframe_lower_func_to_mir(
            fn, ANVIL_MAINFRAME_VARIANT_ZARCH);
        CHECK(mir != NULL,
              "shared literal used by disjoint PHI edges must dominate both edges");
        if (mir) {
            /* Materialized where each edge reads it (left and right), so
             * every use has a dominating definition. */
            size_t edge_zeros = 0u;
            for (size_t index = 0u; index < anvil_mir_num_instrs(mir);
                 index++) {
                anvil_mir_instr_info_t info;
                if (!anvil_mir_get_instr_info(mir, index, &info)) continue;
                const anvil_mir_vreg_info_t *vreg =
                    info.def == ANVIL_MIR_NO_VREG ? NULL
                    : anvil_mir_get_vreg_info(mir, info.def);
                if (info.op == ANVIL_MIR_OP_MOV && (info.block == 1u || info.block == 2u) &&
                    info.has_imm && info.imm == 0 && vreg &&
                    vreg->reg_class == ANVIL_MIR_REG_GPR &&
                    vreg->size_bits == 64u) {
                    edge_zeros++;
                }
            }
            CHECK(edge_zeros == 2u,
                  "a PHI literal shared by two edges is materialized on each");
            char legal_error[256] = { 0 };
            CHECK(anvil_mainframe_verify_mir_legal(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, legal_error, sizeof(legal_error)),
                  legal_error[0] ? legal_error : "every use of the shared literal has a dominating definition");
            CHECK(anvil_mainframe_regalloc_mir(
                      mir, ANVIL_MAINFRAME_VARIANT_ZARCH),
                  "the shared PHI literal should survive register allocation");
            char *text = NULL;
            size_t length = 0u;
            CHECK(anvil_mainframe_emit_mir(
                      mir, ANVIL_MAINFRAME_VARIANT_ZARCH, &text, &length),
                  "the shared PHI literal should emit complete HLASM");
            CHECK(text != NULL && length != 0u,
                  "the shared PHI literal should produce nonempty HLASM");
            free(text);
            anvil_mir_func_destroy(mir);
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_decimal_types_and_hlasm_constants_are_first_class(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
    if (!ctx) return;

    anvil_type_t *packed = anvil_type_decimal_packed(ctx, 7, 2);
    anvil_type_t *zoned = anvil_type_decimal_zoned(ctx, 5, 0);
    CHECK(packed != NULL, "packed decimal type should be created");
    CHECK(zoned != NULL, "zoned decimal type should be created");
    if (packed && zoned) {
        CHECK(anvil_type_decimal_encoding(packed) == ANVIL_DECIMAL_PACKED &&
              anvil_type_decimal_precision(packed) == 7 &&
              anvil_type_decimal_scale(packed) == 2 &&
              anvil_type_size(packed) == 4 &&
              anvil_type_align(packed) == 1,
              "packed decimal(7,2) should occupy 4 bytes");
        CHECK(anvil_type_decimal_encoding(zoned) == ANVIL_DECIMAL_ZONED &&
              anvil_type_decimal_precision(zoned) == 5 &&
              anvil_type_decimal_scale(zoned) == 0 &&
              anvil_type_size(zoned) == 5 &&
              anvil_type_align(zoned) == 1,
              "zoned decimal(5,0) should occupy 5 bytes");
    }

    anvil_module_t *mod = anvil_module_create(ctx, "decimal_globals");
    CHECK(mod != NULL, "decimal module should be created");
    if (mod && packed && zoned) {
        anvil_value_t *packed_global =
            anvil_module_add_global(mod, "packed_amt", packed, ANVIL_LINK_EXTERNAL);
        anvil_value_t *zoned_global =
            anvil_module_add_global(mod, "zoned_code", zoned, ANVIL_LINK_EXTERNAL);
        anvil_global_set_initializer(packed_global,
            anvil_const_decimal(ctx, packed, "-12345"));
        anvil_global_set_initializer(zoned_global,
            anvil_const_decimal(ctx, zoned, "67890"));

        char *asm_text = NULL;
        size_t asm_len = 0;
        CHECK(anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK,
              "decimal globals should codegen for z/Architecture");
        CHECK(asm_text && asm_len > 0,
              "decimal global HLASM output should be non-empty");
        if (asm_text) {
            check_contains(asm_text, "PAC@",
                           "packed decimal global should be emitted under its HLASM name");
            /* -12345 at scale 2 is -12345.00 (DC P'-12345' would have ignored the scale). */
            check_contains(asm_text, "DC    X'1234500D'",
                           "packed decimal global holds its digits at its scale, sign D");
            check_contains(asm_text, "ZON@",
                           "zoned decimal global should be emitted with uppercase symbol");
            check_contains(asm_text, "DC    X'F6F7F8F9C0'",
                           "zoned decimal global holds IBM zoned digits, sign C");
            free(asm_text);
        }
    }

    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_mainframe_power_of_two_multiply_shifts(void)
{
    anvil_mainframe_variant_t variants[] = {
        ANVIL_MAINFRAME_VARIANT_S370, ANVIL_MAINFRAME_VARIANT_S390, ANVIL_MAINFRAME_VARIANT_ZARCH,
    };
    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        bool wide = variants[v] == ANVIL_MAINFRAME_VARIANT_ZARCH;
        anvil_mir_func_t *mir = anvil_mir_func_create("times_eight");
        anvil_mir_vreg_t addr = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, wide ? 64 : 32);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t eight = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t product = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t address_use[] = { addr };
        anvil_mir_vreg_t mul_uses[] = { value, eight };
        anvil_mir_vreg_t store_uses[] = { product, addr };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, addr, 1024) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, value, address_use, 1) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, eight, 8) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_MUL, product, mul_uses, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_uses, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
              "power-of-two multiply MIR should build");
        CHECK(anvil_mainframe_regalloc_mir(mir, variants[v]), "power-of-two multiply should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, variants[v], &text, &len), "power-of-two multiply should emit");
        if (text) {
            const char *shift = strstr(text, "SLL   R");
            const char *comma = shift ? strchr(shift, ',') : NULL;
            CHECK(comma && strncmp(comma, ",3\n", 3) == 0, "x*8 should shift left by 3");
            free(text);
        }
        anvil_mir_func_destroy(mir);
    }
}

static void test_mainframe_emits_interleaved_block_ownership_correctly(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("mf_interleaved");
    CHECK(mir != NULL, "interleaved mainframe MIR should be created");
    if (!mir) return;
    anvil_mir_block_t entry = anvil_mir_current_block(mir);
    anvil_mir_block_t then_block = anvil_mir_add_block(mir, "then");
    anvil_mir_block_t else_block = anvil_mir_add_block(mir, "else");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(
        mir, ANVIL_MIR_REG_GPR, 8);
    CHECK(anvil_mir_set_current_block(mir, entry) &&
          anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, cond, 1) &&
          anvil_mir_set_current_block(mir, then_block) &&
          anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, NULL, 0) &&
          anvil_mir_set_current_block(mir, entry) &&
          anvil_mir_add_cond_branch(mir, cond, then_block, else_block) &&
          anvil_mir_set_current_block(mir, else_block) &&
          anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, NULL, 0),
          "mainframe MIR should permit valid per-block order with interleaved storage");
    CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S390),
          "interleaved mainframe MIR should allocate");
    char *text = NULL;
    size_t len = 0;
    CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                   &text, &len),
          "interleaved mainframe MIR should emit");
    if (text) {
        /* "then" follows the entry block: the branch takes the inverse
         * condition to "else" and falls through (relative on S/390). */
        const char *branch = strstr(text, "         JE    ");
        const char *line_end = branch ? strchr(branch, '\n') : NULL;
        const char *target = branch ? strstr(branch, "#B2") : NULL;  /* else */
        const char *then_label = branch ? strstr(branch, "#B1 DS") : NULL;
        CHECK(branch && target && target < line_end && then_label && branch < then_label,
              "mainframe emitter must select instructions by block, not a false contiguous range");
        free(text);
    }
    anvil_mir_func_destroy(mir);
}

static void test_hlasm_names_are_unique_short_and_fit_the_line(void)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S390);
    if (!ctx) return;
    anvil_module_t *mod = anvil_module_create(ctx, "names");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *fn_type = anvil_type_func(ctx, i32, NULL, 0, false);
    const char *names[] = { "foo", "FOO", "a_function_name_far_longer_than_any_hlasm_external_allows" };
    anvil_func_t *fns[3];
    for (int i = 0; i < 3; i++)
        fns[i] = anvil_func_create(mod, names[i], fn_type, ANVIL_LINK_EXTERNAL);
    for (int i = 0; i < 3; i++) {
        anvil_set_insert_point(ctx, anvil_func_get_entry(fns[i]));
        anvil_value_t *result = anvil_const_i32(ctx, i);
        if (i > 0)
            anvil_build_call_checked(ctx, anvil_func_get_value(fns[i - 1]), NULL, 0, "r", &result);
        anvil_build_ret(ctx, result);
    }
    char *text = NULL;
    size_t len = 0;
    CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "naming module should generate HLASM");
    if (text) {
        check_contains(text, "ENTRY FOO\n", "a plain lowercase name keeps its uppercase spelling");
        check_contains(text, "ALIAS C'FOO'", "an uppercase source name is renamed, so it cannot collide with foo");
        check_contains(text, "ALIAS C'a_function_name_far_longer_than_any_hlasm_external_allX\n               ows'",
                       "a long ALIAS continues in column 16 after a column-72 mark");
        bool short_lines = true;
        for (const char *line = text; *line;) {
            const char *end = strchr(line, '\n');
            size_t length = end ? (size_t)(end - line) : strlen(line);
            /* Column 72 holds only a continuation mark. */
            if (length > 72 || (length == 72 && line[71] == ' '))
                short_lines = false;
            line += length + (end ? 1 : 0);
        }
        CHECK(short_lines, "HLASM statements must end by column 71");
        free(text);
    }
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* A chain of `blocks` compare-and-branch blocks: long enough on S/370 to
 * outgrow one base register when blocks is large. */
static char *s370_chain_text(int blocks)
{
    anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_S370);
    if (!ctx) return NULL;
    anvil_module_t *mod = anvil_module_create(ctx, "s370_long");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = { i32 };
    anvil_func_t *fn = anvil_func_create(mod, "chain", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *done = anvil_block_create(fn, "done");
    anvil_block_t *current = anvil_func_get_entry(fn);
    anvil_value_t *value = anvil_func_get_param(fn, 0);
    for (int i = 0; i < blocks; i++) {
        anvil_set_insert_point(ctx, current);
        value = anvil_build_add(ctx, anvil_build_mul(ctx, value, anvil_const_i32(ctx, 3), "m"), anvil_const_i32(ctx, i * 7 + 1), "v");
        anvil_block_t *next = anvil_block_create(fn, "next");
        anvil_value_t *hit = anvil_build_cmp_eq(ctx, value, anvil_const_i32(ctx, 123456 + i), "hit");
        anvil_build_br_cond(ctx, hit, done, next);
        current = next;
    }
    anvil_set_insert_point(ctx, current);
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, done);
    anvil_build_ret(ctx, anvil_const_i32(ctx, 9));
    char *text = NULL;
    size_t len = 0;
    if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK)
        text = NULL;
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    return text;
}

static void test_s370_long_functions_branch_through_the_pool(void)
{
    char *small = s370_chain_text(4);
    CHECK(small && strstr(small, "USING CHAIN,R12") && !strstr(small, "BAL   R12,12(,R15)"),
          "a short S/370 function keeps its entry-point base");
    free(small);

    /* 250 blocks: over 4 KB of code, with a literal pool under 4 KB. */
    char *large = s370_chain_text(250);
    CHECK(large != NULL, "a long S/370 function should generate");
    if (large) {
        /* Assembler XF numbers the pool's label, its text beside its LTORG. */
        check_contains(large, "BAL   R12,12(,R15)\n         DC    AL4(#", "a long S/370 function bases R12 on its literal pool");
        check_contains(large, "\n         L     R12,0(,R12)\n         USING #", "a long S/370 function bases R12 on its literal pool");
        check_contains(large, " LTORG                CHAIN#LIT\n", "the pool carries the base label");
        check_contains(large, "BCR   8,R15", "conditional branches go through a loaded address");
        bool based = false;
        for (const char *line = large; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
            /* Based branches are B<cond> or BC with a label operand. */
            if (!strncmp(line, "         B", 10) && strncmp(line, "         BCR", 12) && strncmp(line, "         BALR", 13) &&
                strncmp(line, "         BR ", 12) && strncmp(line, "         BAL ", 13) && strncmp(line, "         BASR", 13))
                based = true;
        }
        CHECK(!based, "no based branch remains in a long S/370 function");
        free(large);
    }

    /* A pool past one base register cannot be addressed: refused. */
    char *too_large = s370_chain_text(1400);
    CHECK(too_large == NULL, "a literal pool over 4 KB is refused rather than emitted unassemblable");
    free(too_large);
}

static void test_mainframe_internal_labels_do_not_truncate(void)
{
    char name[96];
    memset(name, 'a', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    anvil_mir_func_t *mir = anvil_mir_func_create(name);
    CHECK(mir != NULL, "maximum supported mainframe name should create MIR");
    if (mir) {
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t result = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t uses[] = { a, b };
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, a, 1) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, b, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_EQ, result, uses, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "long-name mainframe MIR stream should build");
        CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S390),
              "long-name mainframe MIR should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                       &text, &len),
              "95-character mainframe name should emit without truncating internals");
        CHECK(text && strstr(text, "#CMP_E_0"),
              "long internal compare label suffix must remain intact");
        free(text);
        anvil_mir_func_destroy(mir);
    }

    char too_long[600];
    memset(too_long, 'b', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';
    mir = anvil_mir_func_create(too_long);
    if (mir) {
        anvil_mir_vreg_t live = anvil_mir_add_vreg_ex(
            mir, ANVIL_MIR_REG_GPR, 32);
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, live, 0) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE,
                                  ANVIL_MIR_NO_VREG, &live, 1) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "overlong-name MIR should build structurally");
        CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S390),
              "overlong-name MIR should allocate before emitter name validation");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                       &text, &len) && text && strstr(text, "BBB@") &&
                  !strstr(text, "bbbbbbbb") && !strstr(text, "BBBB"),
              "an overlong source name takes its hashed HLASM spelling, never a cut one");
        free(text);
        anvil_mir_func_destroy(mir);
    }
}

static void test_mainframe_string_literals_preserve_ir_bytes(void)
{
    anvil_mir_func_t *mir = anvil_mir_func_create("string_bytes");
    const char *label = NULL;
    CHECK(mir && anvil_mir_add_string_literal(mir, "A\n\200", &label) >= 0 &&
          label && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET,
                                       ANVIL_MIR_NO_VREG, NULL, 0),
          "mainframe byte-exact string MIR should construct");
    if (!mir) return;
    CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_S390),
          "mainframe byte-exact string MIR should allocate");
    char *text = NULL;
    size_t len = 0;
    CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_S390,
                                   &text, &len),
          "mainframe byte-exact string MIR should emit");
    CHECK(text && strstr(text, "DC    X'410A8000'"),
          "mainframe string literals must retain control/high bytes and NUL");
    free(text);
    anvil_mir_func_destroy(mir);
}

/* BYVAL arguments travel as the address of a fresh per-call copy and an
 * SRET function returns its result address in R15 (ANVIL MVS arena). */
static void test_mainframe_aggregates_by_value(void)
{
    const anvil_arch_t arches[] = { ANVIL_ARCH_S390, ANVIL_ARCH_ZARCH };
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(arches[a]);
        if (!ctx) continue;
        CHECK(anvil_ctx_supports_param_attr(ctx, ANVIL_PARAM_BYVAL) && anvil_ctx_supports_param_attr(ctx, ANVIL_PARAM_SRET),
              "mainframe targets should lower BYVAL/SRET");
        anvil_module_t *mod = anvil_module_create(ctx, "agg");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *fields[] = { i32, i32, i32 };
        anvil_type_t *rec = anvil_type_struct(ctx, NULL, fields, 3);
        anvil_type_t *rec_p = anvil_type_ptr(ctx, rec);
        anvil_type_t *void_t = anvil_type_void(ctx);
        anvil_type_t *params[] = { rec_p };
        anvil_param_attr_t byval[] = { ANVIL_PARAM_BYVAL }, sret[] = { ANVIL_PARAM_SRET };

        anvil_func_t *take = anvil_func_declare(mod, "take", anvil_type_func_attrs(ctx, void_t, params, byval, 1, false, ANVIL_CC_DEFAULT));
        anvil_func_t *caller = anvil_func_create(mod, "caller", anvil_type_func(ctx, void_t, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
        anvil_value_t *object = anvil_build_alloca(ctx, rec, "object");
        anvil_value_t *args[] = { object };
        anvil_value_t *ignored = NULL;
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(take), args, 1, "", &ignored) && anvil_build_ret_void(ctx),
              "BYVAL call should build");

        anvil_func_t *make = anvil_func_create(mod, "make", anvil_type_func_attrs(ctx, void_t, params, sret, 1, false, ANVIL_CC_DEFAULT),
                                               ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(make));
        anvil_value_t *field = anvil_build_struct_gep(ctx, rec, anvil_func_get_param(make, 0), 1, "field");
        CHECK(field && anvil_build_store(ctx, anvil_const_i32(ctx, 7), field) && anvil_build_ret_void(ctx),
              "SRET function should build");

        anvil_mainframe_variant_t variant = arches[a] == ANVIL_ARCH_ZARCH ? ANVIL_MAINFRAME_VARIANT_ZARCH : ANVIL_MAINFRAME_VARIANT_S390;
        anvil_mir_func_t *mir = anvil_mainframe_lower_func_to_mir(caller, variant);
        size_t frame_addrs = 0, offset_loads = 0;
        anvil_mir_vreg_t passed = ANVIL_MIR_NO_VREG, object_addr = ANVIL_MIR_NO_VREG;
        for (size_t i = 0; mir && i < anvil_mir_num_instrs(mir); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(mir, i, &info)) continue;
            if (info.op == ANVIL_MIR_OP_FRAME_ADDR && ++frame_addrs == 1) object_addr = info.def;
            if (info.op == ANVIL_MIR_OP_LOAD && info.has_imm && info.imm > 0) offset_loads++;
            if (info.op == ANVIL_MIR_OP_CALL_STACK_ARG) passed = anvil_mir_get_instr_use(mir, i, 0);
        }
        CHECK(frame_addrs >= 2 && offset_loads >= 1 && passed != ANVIL_MIR_NO_VREG && passed != object_addr,
              "a BYVAL argument passes the address of a fresh copy");
        anvil_mir_func_destroy(mir);

        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "aggregate module should emit HLASM");
        const char *make_body = text ? strstr(text, "\nMAKE ") : NULL;
        check_contains(make_body, arches[a] == ANVIL_ARCH_ZARCH ? "LGR   R15," : "LR    R15,", "an SRET function returns its result address in R15");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* 64-bit integers on 31-bit targets: two parameter-list entries per
 * argument, results in R15 (high) and R0 (low), the multiplication through
 * the run-time helper. */
static void test_mainframe_word_pairs(void)
{
    const anvil_arch_t arches[] = { ANVIL_ARCH_S370, ANVIL_ARCH_S390 };
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(arches[a]);
        if (!ctx) continue;
        anvil_module_t *mod = anvil_module_create(ctx, "pairs");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_type_t *params[] = { i64, i64 };
        anvil_func_t *mul = anvil_func_create(mod, "mul64", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(mul));
        anvil_value_t *product = anvil_build_mul(ctx, anvil_func_get_param(mul, 0), anvil_func_get_param(mul, 1), "product");
        CHECK(product && anvil_build_ret(ctx, product), "64-bit multiply should build");

        anvil_func_t *caller = anvil_func_create(mod, "twice", anvil_type_func(ctx, i64, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(caller));
        anvil_value_t *args[] = { anvil_func_get_param(caller, 0), anvil_const_i64(ctx, 2) };
        anvil_value_t *result = NULL;
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(mul), args, 2, "result", &result) && result &&
              anvil_build_ret(ctx, anvil_build_add(ctx, result, anvil_const_i64(ctx, 1), "sum")),
              "64-bit call should build");

        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "31-bit module with 64-bit integers should emit HLASM");
        const char *mul_body = text ? strstr(text, "\nMUL64 ") : NULL;
        const char *twice_body = text ? strstr(text, "\nTWICE ") : NULL;
        check_contains(mul_body, "L     R14,12(,R1)", "a 64-bit argument pair takes two parameter-list entries");
        check_contains(mul_body, "MR    R0,", "a 64-bit multiply is inline (MR, its high word corrected)");
        CHECK(mul_body && !strstr(mul_body, "__MULDI3"), "a 64-bit multiply needs no run-time helper");
        check_contains(mul_body, "LR    R0,", "the low word of a 64-bit result returns in R0");
        check_contains(mul_body, "LM    R1,R12,24(R13)", "the epilogue keeps R0 for a pair result");
        check_contains(twice_body, ",R0\n", "a caller reads the low result word from R0");
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* Immediate operands follow the CPU model: no AHI/CHI on S/370 (literal or
 * register forms), CHI from the S/390 relative-and-immediate facility,
 * NILF/XILF with the z9 extended immediates; under the MVS linkage an add
 * of a constant is logical (LHI into R0 and ALR, ALFI with the extended
 * immediates: doc/MAINFRAME.md, the program mask); a compare feeding a branch
 * branches on the condition code. */
static void test_mainframe_immediates_follow_cpu_model(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *present[3];
        const char *absent;
    } cases[] = {
        { ANVIL_ARCH_S370, ANVIL_CPU_S370_BASE, { "C     ", "=F'100'", "N     " }, "AHI" },
        { ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, { "CHI   ", "LHI   R0,7\n         ALR   R", "N     " }, "AHI" },
        { ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z10, { "CIJNL R2,100,", "ALFI  R", "NILF  " }, "=F'65280'" },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(cases[c].arch);
        if (!ctx) continue;
        CHECK(anvil_ctx_set_cpu(ctx, cases[c].cpu) == ANVIL_OK, "mainframe CPU model should be selectable");
        anvil_module_t *mod = anvil_module_create(ctx, "imm");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = { i32 };
        anvil_func_t *fn = anvil_func_create(mod, "imm_pick", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_block_t *small = anvil_block_create(fn, "small");
        anvil_block_t *large = anvil_block_create(fn, "large");
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *x = anvil_func_get_param(fn, 0);
        anvil_value_t *less = anvil_build_cmp_lt(ctx, x, anvil_const_i32(ctx, 100), "less");
        CHECK(less && anvil_build_br_cond(ctx, less, small, large), "branch should build");
        anvil_set_insert_point(ctx, small);
        anvil_value_t *sum = anvil_build_add(ctx, x, anvil_const_i32(ctx, 7), "sum");
        CHECK(sum && anvil_build_ret(ctx, sum), "small path should build");
        anvil_set_insert_point(ctx, large);
        anvil_value_t *masked = anvil_build_and(ctx, x, anvil_const_i32(ctx, 0xff00), "masked");
        CHECK(masked && anvil_build_ret(ctx, masked), "large path should build");

        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "immediate module should emit HLASM");
        if (text) {
            for (size_t p = 0; p < 3; p++)
                check_contains(text, cases[c].present[p], "the immediate form should match the CPU model");
            CHECK(strstr(text, cases[c].absent) == NULL, "a facility the CPU model lacks must not be used");
            CHECK(strstr(text, "LTR") == NULL, "a compare feeding a branch should branch on the condition code");
        }
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* p[-1] + p[-2] (i32, i16) stored to p[-3] (i8), and a double at p - 8:
 * negative displacements take the long-displacement forms (LY, LHY or the
 * extending LGH, STCY, LDY) where the CPU has them; without them the
 * displacement goes into an index register. */
static void test_zarch_long_displacements_follow_cpu_model(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        bool long_disp;
    } cases[] = {{ANVIL_CPU_ZARCH_Z196, true}, {ANVIL_CPU_ZARCH_Z990, true}, {ANVIL_CPU_ZARCH_Z900, false}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
        if (!ctx)
            continue;
        CHECK(anvil_ctx_set_cpu(ctx, cases[c].cpu) == ANVIL_OK, "z/Architecture CPU model should be selectable");
        anvil_module_t *mod = anvil_module_create(ctx, "disp");
        anvil_type_t *i32 = anvil_type_i32(ctx), *i16 = anvil_type_i16(ctx), *i8 = anvil_type_i8(ctx), *f64 = anvil_type_f64(ctx);
        anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), anvil_type_ptr(ctx, i16), anvil_type_ptr(ctx, i8), anvil_type_ptr(ctx, f64)};
        anvil_func_t *fn = anvil_func_create(mod, "back", anvil_type_func(ctx, f64, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *minus1 = anvil_const_i64(ctx, -1), *minus2 = anvil_const_i64(ctx, -2), *minus3 = anvil_const_i64(ctx, -3);
        anvil_value_t *word = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(fn, 0), &minus1, 1, "w.at"), "w");
        anvil_value_t *half = anvil_build_load(ctx, i16, anvil_build_gep(ctx, i16, anvil_func_get_param(fn, 1), &minus2, 1, "h.at"), "h");
        anvil_value_t *sum = anvil_build_add(ctx, word, anvil_build_sext(ctx, half, i32, "hw"), "sum");
        anvil_build_store(ctx, anvil_build_trunc(ctx, sum, i8, "byte"), anvil_build_gep(ctx, i8, anvil_func_get_param(fn, 2), &minus3, 1, "b.at"));
        anvil_value_t *real = anvil_build_load(ctx, f64, anvil_build_gep(ctx, f64, anvil_func_get_param(fn, 3), &minus1, 1, "d.at"), "d");
        CHECK(anvil_build_ret(ctx, real), "the function should build");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "negative displacements should emit HLASM");
        if (text && cases[c].long_disp) {
            check_contains(text, "LY    ", "a word at -4 loads with LY");
            /* LGH, the extending load (extended immediates), is RXY too. */
            CHECK(strstr(text, "LHY   R3,-4(") || strstr(text, "LGH   R3,-4("), "a halfword at -4 loads with LHY or LGH");
            check_contains(text, "STCY  ", "a byte at -3 stores with STCY");
            check_contains(text, "LDY   ", "a double at -8 loads with LDY");
            CHECK(strstr(text, ",-4(") || strstr(text, ",-3(") || strstr(text, ",-8("), "the displacement is negative");
        } else if (text) {
            CHECK(!strstr(text, "LY    ") && !strstr(text, "LHY") && !strstr(text, "STCY") && !strstr(text, "LDY") && !strstr(text, "-4(") &&
                      !strstr(text, "-3(") && !strstr(text, "-8("),
                  "without long displacements no RXY form or negative displacement appears");
        }
        if (failures && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* The address of a local past LA's 12-bit displacement, passed to a call:
 * one LAY from R11 within 20 signed bits on a CPU with long displacements
 * (z990 on), otherwise the offset loaded and added (ALGR). */
static void test_zarch_far_frame_address(void)
{
    enum { FAR_BYTES = 8192 };
    static const struct {
        anvil_cpu_model_t cpu;
        bool lay;
    } cases[] = {{ANVIL_CPU_ZARCH_Z196, true}, {ANVIL_CPU_ZARCH_Z990, true}, {ANVIL_CPU_ZARCH_Z900, false}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(ANVIL_ARCH_ZARCH);
        if (!ctx)
            continue;
        CHECK(anvil_ctx_set_cpu(ctx, cases[c].cpu) == ANVIL_OK, "z/Architecture CPU model should be selectable");
        anvil_module_t *mod = anvil_module_create(ctx, "far_local");
        anvil_type_t *i8 = anvil_type_i8(ctx), *i64 = anvil_type_i64(ctx);
        anvil_type_t *ptr = anvil_type_ptr(ctx, i64);
        anvil_func_t *sink = anvil_func_declare(mod, "sink", anvil_type_func(ctx, anvil_type_void(ctx), &ptr, 1, false));
        anvil_func_t *fn = anvil_func_create(mod, "far_local", anvil_type_func(ctx, i64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *bulk = anvil_build_alloca(ctx, anvil_type_array(ctx, i8, FAR_BYTES), "bulk");
        anvil_value_t *far = anvil_build_alloca(ctx, i64, "far");
        anvil_value_t *ignored = NULL;
        anvil_value_t *bytes = anvil_build_bitcast(ctx, bulk, ptr, "bulk.words");
        bool built = anvil_build_call_checked(ctx, anvil_func_get_value(sink), &bytes, 1, NULL, &ignored) &&
                     anvil_build_call_checked(ctx, anvil_func_get_value(sink), &far, 1, NULL, &ignored);
        CHECK(built && anvil_build_ret(ctx, anvil_build_load(ctx, i64, far, "kept")), "the far local function should build");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_module_codegen(mod, &text, &len) == ANVIL_OK && text, "a far local's address should emit HLASM");
        if (text && cases[c].lay)
            CHECK(strstr(text, "         LAY   ") && strstr(text, "(,R11)") && !strstr(text, "         ALGR  "),
                  "a far local's address is one LAY from R11");
        else if (text)
            CHECK(!strstr(text, "         LAY   ") && strstr(text, "         ALGR  "), "without long displacements the offset is added");
        if (failures && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* x & 1 tested by the branch with a value reloaded between the mask and
 * its compare.  A byte's reload clears the register first (XR), and a
 * reload from a slot past every displacement the CPU has adds its address
 * first (ALGR): both write the condition code, so the compare is printed
 * after them and the code of the mask (RISBG, or a test under mask) does
 * not decide the branch.  A word's reload from a near slot (L), or from one
 * that LAY reaches with the long-displacement facility, leaves the
 * condition code: the mask's decides.  A KEEPALIVE of the mask's result
 * after the reload (it prints nothing) keeps the mask where it is:
 * anvil_mir_sink_tested_operations moves the operation a compare tests only past
 * instructions that do not read its result.  A compare fused into its
 * branch (`CIJ`, from z10) compares again by itself. */
static void test_zarch_condition_code_across_reload(void)
{
    enum { LIVE = 20, FAR_FRAME = 8192, BEYOND_LONG_FRAME = 1 << 20 };
    static const struct {
        const char *name;
        bool narrow;
        int frame;
        anvil_cpu_model_t cpu;
        bool again;
        bool lay;
    } cases[] = {
        {"tm_word", false, 0, ANVIL_CPU_ZARCH_Z196, false, false},
        {"tm_byte", true, 0, ANVIL_CPU_ZARCH_Z196, true, false},
        {"tm_far", false, FAR_FRAME, ANVIL_CPU_ZARCH_Z196, false, true},
        {"tm_far_z900", false, FAR_FRAME, ANVIL_CPU_ZARCH_Z900, true, false},
        {"tm_beyond", false, BEYOND_LONG_FRAME, ANVIL_CPU_ZARCH_Z196, true, false},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        bool narrow = cases[c].narrow;
        anvil_mir_func_t *mir = anvil_mir_func_create(cases[c].name);
        CHECK(mir != NULL, "test-under-mask MIR should be created");
        if (!mir)
            return;
        anvil_mir_block_t entry = anvil_mir_current_block(mir);
        anvil_mir_block_t odd = anvil_mir_add_block(mir, "odd"), even = anvil_mir_add_block(mir, "even");
        anvil_mir_vreg_t seed = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, narrow ? 8 : 32, false);
        anvil_mir_vreg_t copy = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, narrow ? 8 : 32, false);
        anvil_mir_vreg_t bit = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32), one = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t zero = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32), set = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t live[LIVE];
        anvil_mir_vreg_t seeds[] = {seed, seed};
        if (cases[c].frame)
            CHECK(anvil_mir_add_frame_slot(mir, cases[c].frame, 8) >= 0, "a large frame object places the spill slots past a displacement");
        bool built = anvil_mir_set_current_block(mir, entry) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, seed, 0) &&
                     anvil_mir_add_instr(mir, narrow ? ANVIL_MIR_OP_TRUNC : ANVIL_MIR_OP_ADD, value, seeds, narrow ? 1 : 2);
        for (size_t i = 0; i < LIVE; i++) {
            live[i] = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
            anvil_mir_vreg_t uses[] = {i ? live[i - 1] : seed, seed};
            built = built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, live[i], uses, 2);
        }
        anvil_mir_vreg_t source = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t summed[] = {live[0], seed}, masked[] = {source, one}, tested[] = {bit, zero};
        built = built && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, zero, 0) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, source, summed, 2) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_AND, bit, masked, 2) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, copy, &value, 1) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &bit, 1) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_NE, set, tested, 2) && anvil_mir_add_cond_branch(mir, set, odd, even) &&
                anvil_mir_set_current_block(mir, odd);
        for (size_t i = 0; i < LIVE; i++)
            built = built && anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &live[i], 1, (int64_t)i);
        built = built && anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &copy, 1, LIVE) &&
                anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &value, 1, LIVE + 1) &&
                anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "sink", ANVIL_CC_MVS, false, 0) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(mir, even) &&
                anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, &copy, 1, 0) &&
                anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, NULL, 0, "sink", ANVIL_CC_MVS, false, 0) &&
                anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        CHECK(built, "test-under-mask MIR should build");
        anvil_cpu_features_t features = anvil_cpu_model_features(cases[c].cpu);
        char *text = NULL;
        size_t len = 0;
        bool emitted = built && anvil_mainframe_regalloc_mir_features(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, features) &&
                       anvil_mainframe_emit_mir_features(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, features, &text, &len) && text;
        CHECK(emitted, "test-under-mask MIR should allocate and emit");
        bool reloaded = false;
        for (size_t i = 0; emitted && i + 1 < anvil_mir_num_instrs(mir); i++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(mir, i, &info) && info.op == ANVIL_MIR_OP_AND)
                for (size_t at = i + 1; at < anvil_mir_num_instrs(mir) && anvil_mir_get_instr_info(mir, at, &info) && info.op != ANVIL_MIR_OP_CMP_NE; at++)
                    reloaded = reloaded || info.op == ANVIL_MIR_OP_SPILL_LOAD;
        }
        CHECK(reloaded, "a reload lies between the mask and its compare");
        const char *mask = text ? strstr(text, "         RISBG ") : NULL;
        if (!mask && text)
            mask = strstr(text, "         TMLL  ");
        /* A z900 has neither: the mask is an AND with a pool word. */
        if (!mask && text)
            mask = strstr(text, "         N     ");
        const char *reload = mask ? strstr(mask, narrow ? "         IC    " : "         L     ") : NULL;
        const char *branch = reload ? strstr(reload, "         J") : NULL;
        const char *fused = reload ? strstr(reload, "         CIJ") : NULL;
        const char *compare = reload ? strstr(reload, "         CHI   ") : NULL;
        bool compared = (compare && compare < branch) || (fused && (!branch || fused < branch));
        if (fused && (!branch || fused < branch))
            branch = fused;
        char message[96];
        bool again = cases[c].again;
        snprintf(message, sizeof(message), "%s reload: the branch %s", cases[c].name,
                 again ? "compares again after the reload" : "reads the mask's condition code");
        CHECK(branch && compared == again, message);
        /* The reload's own address: a LAY between the mask and it. */
        const char *lay_at = mask ? strstr(mask, "         LAY   R14,") : NULL;
        bool lay = lay_at && reload && lay_at < reload;
        snprintf(message, sizeof(message), "%s reload: the far slot's address %s", cases[c].name, cases[c].lay ? "is one LAY" : "takes no LAY");
        CHECK(lay == cases[c].lay, message);
        if (!(branch && compared == again && lay == cases[c].lay) && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_mir_func_destroy(mir);
    }
}

/* A COPY between a general register and a floating or vector one (the
 * lowering moves such an image by BITCAST, R341) is refused: its register
 * names would be register numbers of the other file to the assembler. */
static void test_copy_across_register_files_is_refused(void)
{
    /* The first: a copy among the general registers, which prints. */
    static const anvil_mir_reg_class_t classes[] = {ANVIL_MIR_REG_GPR, ANVIL_MIR_REG_FPR, ANVIL_MIR_REG_VECTOR};
    for (size_t c = 0; c < sizeof(classes) / sizeof(classes[0]); c++) {
        for (int into_gpr = 0; into_gpr < 2; into_gpr++) {
            anvil_mir_func_t *mir = anvil_mir_func_create("across");
            anvil_mir_vreg_t gpr = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t other = anvil_mir_add_vreg_ex(mir, classes[c], classes[c] == ANVIL_MIR_REG_VECTOR ? 128 : 64);
            anvil_mir_vreg_t from = into_gpr ? other : gpr, to = into_gpr ? gpr : other;
            bool built = anvil_mir_set_fixed_reg(mir, gpr, 2) && anvil_mir_set_fixed_reg(mir, other, 1) && anvil_mir_set_live_in(mir, from, true) &&
                         anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, to, &from, 1) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &to, 1) &&
                         anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
            anvil_cpu_features_t features = anvil_cpu_model_features(ANVIL_CPU_ZARCH_Z13);
            anvil_mir_func_set_cpu_features(mir, features);
            char *text = NULL;
            size_t len = 0;
            bool printed = built && anvil_mainframe_emit_mir_features(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, features, &text, &len);
            bool same = classes[c] == ANVIL_MIR_REG_GPR;
            CHECK(built && printed == same, same ? "a copy among the general registers prints"
                                                 : "a copy between a general register and another file is refused, not printed as LGR, LDR or VLR");
            if (printed && !same && text)
                fprintf(stderr, "%s\n", text);
            free(text);
            anvil_mir_func_destroy(mir);
        }
    }
}

/* A byte constant kept in a fixed register (a constant rematerialized for a
 * spill is one: the registerless marking never saw it) and only stored: the
 * printer skips its MOV, as the store takes the byte in place (MVI), so the
 * store must be the MVI, not an STC of the register the MOV never wrote. */
static void test_systemz_stores_unmaterialized_byte_in_place(void)
{
    const anvil_mainframe_variant_t variants[] = { ANVIL_MAINFRAME_VARIANT_S370, ANVIL_MAINFRAME_VARIANT_S370_XA, ANVIL_MAINFRAME_VARIANT_S390, ANVIL_MAINFRAME_VARIANT_ZARCH };
    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("unmaterialized_byte");
        uint16_t pointer_bits = variants[v] == ANVIL_MAINFRAME_VARIANT_ZARCH ? 64 : 32;
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, pointer_bits);
        anvil_mir_vreg_t byte = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t store_uses[] = { byte, address };
        CHECK(anvil_mir_set_fixed_reg(mir, byte, 5), "the byte should be fixed in R5");
        CHECK(anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, address, 4096) &&
              anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, byte, 66) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_uses, 2) &&
              anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
              "the unmaterialized byte MIR should build");
        CHECK(anvil_mainframe_regalloc_mir(mir, variants[v]), "the unmaterialized byte MIR should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, variants[v], &text, &len) && text, "the unmaterialized byte MIR should emit");
        if (text) {
            check_contains(text, "MVI   0(", "a byte the printer never loads into R5 should be stored in place");
            CHECK(!strstr(text, "STC   R5"), "the store should not read R5, which nothing wrote");
            free(text);
        }
        anvil_mir_func_destroy(mir);
    }
}

/* A constant 5 fixed in R5 after the registerless marking, as the spill
 * materialization adds one, read by an add that takes it in place: its load
 * prints nothing (anvil_mir_isel_in_place), so whatever prints R5 must have
 * loaded it. Shapes: s = a + b; h = x + (s u< b) + y with the constant as x
 * (the carry chain's incoming value: the chain must give way), then as y
 * (its chained addend, which the step loads into R0), then r = zext(w) + c
 * (LLGFR and AGHI: the widening fold leaves the constant to the add), on
 * z/Architecture, the model with the 64-bit carry and widening forms. */
static void test_zarch_carry_and_widening_read_no_unmaterialized_constant(void)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_mir_func_t *mir = anvil_mir_func_create("unmaterialized_operand");
        anvil_mir_vreg_t constant = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
        CHECK(anvil_mir_set_fixed_reg(mir, constant, 5), "the constant should be fixed in R5");
        bool built;
        if (shape < 2) {
            anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t other = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64), low = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t flag = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 8), carry = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t partial = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64), high = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t x = shape == 0 ? constant : other, y = shape == 0 ? other : constant;
            anvil_mir_vreg_t operands[] = {a, b}, sum_check[] = {low, b}, flag_use[] = {flag}, step[] = {carry, x}, chained[] = {partial, y};
            anvil_mir_vreg_t results[] = {low, high};
            built = anvil_mir_add_instr(mir, ANVIL_MIR_OP_MOV, a, NULL, 0) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_MOV, b, NULL, 0) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_MOV, other, NULL, 0) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, constant, 5) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, low, operands, 2) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_CMP_ULT, flag, sum_check, 2) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_ZEXT, carry, flag_use, 1) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, partial, step, 2) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, high, chained, 2) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, results, 2);
        } else {
            anvil_mir_vreg_t word = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 32), wide = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(mir, ANVIL_MIR_REG_GPR, 64);
            anvil_mir_vreg_t word_use[] = {word}, addends[] = {wide, constant}, kept[] = {sum};
            built = anvil_mir_add_instr(mir, ANVIL_MIR_OP_MOV, word, NULL, 0) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, constant, 5) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_ZEXT, wide, word_use, 1) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, sum, addends, 2) &&
                    anvil_mir_add_instr(mir, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 1);
        }
        CHECK(built && anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0), "the unmaterialized operand MIR should build");
        CHECK(anvil_mainframe_regalloc_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH), "the unmaterialized operand MIR should allocate");
        char *text = NULL;
        size_t len = 0;
        CHECK(anvil_mainframe_emit_mir(mir, ANVIL_MAINFRAME_VARIANT_ZARCH, &text, &len) && text, "the unmaterialized operand MIR should emit");
        if (text) {
            bool loaded = !strstr(text, "R5") || strstr(text, "R5,5\n");
            CHECK(loaded, shape == 0   ? "z/Architecture: a carry's constant x held in no register is read from no register"
                          : shape == 1 ? "z/Architecture: a carry's constant addend held in no register is read from no register"
                                       : "z/Architecture: a widening fold's constant operand held in no register is read from no register");
            if (!loaded)
                fprintf(stderr, "%s\n", text);
            free(text);
        }
        anvil_mir_func_destroy(mir);
    }
}

/* A bitcast between the general and floating registers, and a value
 * stored from one file and loaded into the other in one block (forwarded
 * as such a bitcast before allocation), move the bits through the frame's
 * floating temporary on every model, in both directions and both widths
 * the general registers hold. */
static void test_mainframe_bitcast_between_register_files(void)
{
    const struct {
        anvil_arch_t arch;
        bool wide;
        const char *temporary;
    } cases[] = {
        { ANVIL_ARCH_S370, false, ",72(,R11)\n" },
        { ANVIL_ARCH_S370_XA, false, ",72(,R11)\n" },
        { ANVIL_ARCH_S390, false, ",72(,R11)\n" },
        { ANVIL_ARCH_ZARCH, true, ",144(,R11)\n" },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        anvil_ctx_t *ctx = new_mainframe_ctx(cases[c].arch);
        if (!ctx)
            continue;
        /* Optimized: unoptimized code keeps PUN's slot (anvil_mir_func_set_keep_frame_memory). */
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_BASIC);
        anvil_module_t *mod = anvil_module_create(ctx, "register_files");
        size_t widths = cases[c].wide ? 2 : 1;
        for (size_t w = 0; mod && w < widths; w++) {
            anvil_type_t *integer = w ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
            anvil_type_t *floating = w ? anvil_type_f64(ctx) : anvil_type_f32(ctx);
            anvil_type_t *to_float = anvil_type_func(ctx, floating, &integer, 1, false);
            anvil_type_t *to_integer = anvil_type_func(ctx, integer, &floating, 1, false);
            char name[32];
            snprintf(name, sizeof(name), "BITF%zu", w);
            anvil_func_t *fn = anvil_func_create(mod, name, to_float, ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_build_ret(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(fn, 0), floating, "bits"));
            snprintf(name, sizeof(name), "BITI%zu", w);
            fn = anvil_func_create(mod, name, to_integer, ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_build_ret(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(fn, 0), integer, "bits"));
            snprintf(name, sizeof(name), "PUN%zu", w);
            fn = anvil_func_create(mod, name, to_float, ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
            anvil_value_t *slot = anvil_build_alloca(ctx, integer, "slot");
            anvil_build_store(ctx, anvil_func_get_param(fn, 0), slot);
            anvil_value_t *view = anvil_build_bitcast(ctx, slot, anvil_type_ptr(ctx, floating), "view");
            anvil_build_ret(ctx, anvil_build_load(ctx, floating, view, "value"));
        }
        char *asm_text = NULL;
        size_t asm_len = 0;
        CHECK(mod && anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK, "bitcasts between register files should codegen");
        for (size_t w = 0; asm_text && w < widths; w++) {
            char into_fpr[64];
            char into_gpr[64];
            snprintf(into_fpr, sizeof(into_fpr), "%s         %s F", cases[c].temporary, w ? "LD   " : "LE   ");
            snprintf(into_gpr, sizeof(into_gpr), "%s         %s R", cases[c].temporary, w ? "LG   " : "L    ");
            CHECK(count_occurrences(asm_text, into_fpr) >= 2, "a general register's bits should reach an FPR through the temporary");
            CHECK(strstr(asm_text, into_gpr) != NULL, "an FPR's bits should reach a general register through the temporary");
            CHECK(strstr(asm_text, w ? "         LDR   F0,R" : "         LER   F0,R") == NULL &&
                      strstr(asm_text, w ? "LGR   R2,F" : "LR    R2,F") == NULL,
                  "no register copy should name the other register file");
        }
        free(asm_text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* S/390 code on a z/Architecture CPU keeps to 31-bit registers: the CPU's
 * 64-bit feature is not effective there, so a 64-bit absolute value and
 * rotate lower as register pairs, never LPGR or RLLG. */
static void test_s390_on_zarch_cpu(void)
{
    static const anvil_cpu_model_t cpus[] = {ANVIL_CPU_ZARCH_Z900, ANVIL_CPU_ZARCH_Z15};
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t c = 0; c < sizeof(cpus) / sizeof(cpus[0]); c++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S390, NULL);
            if (!ctx)
                continue;
            anvil_ctx_set_cpu(ctx, cpus[c]);
            anvil_ctx_set_opt_level(ctx, levels[l]);
            CHECK(!(anvil_ctx_get_cpu_features(ctx) & ANVIL_FEATURE_ZARCH_64BIT), "S/390 on a z/Architecture CPU has no 64-bit registers");
            anvil_module_t *mod = anvil_module_create(ctx, "WIDE");
            anvil_type_t *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx);
            anvil_type_t *signed_params[] = {i64}, *unsigned_params[] = {u64};
            anvil_func_t *magnitude = anvil_func_create(mod, "MAGNITUD", anvil_type_func(ctx, i64, signed_params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(magnitude));
            anvil_build_ret(ctx, anvil_build_abs(ctx, anvil_func_get_param(magnitude, 0), "abs"));
            anvil_func_t *rotate = anvil_func_create(mod, "ROTATE", anvil_type_func(ctx, u64, unsigned_params, 1, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(rotate));
            anvil_value_t *x = anvil_func_get_param(rotate, 0);
            anvil_value_t *high = anvil_build_shl(ctx, x, anvil_const_u64(ctx, 13), "high");
            anvil_value_t *low = anvil_build_shr(ctx, x, anvil_const_u64(ctx, 51), "low");
            anvil_build_ret(ctx, anvil_build_or(ctx, high, low, "rotated"));
            char *asm_text = NULL;
            size_t asm_len = 0;
            bool built = anvil_module_codegen(mod, &asm_text, &asm_len) == ANVIL_OK && asm_text;
            CHECK(built, "S/390 on a z/Architecture CPU lowers a 64-bit absolute value and rotate");
            CHECK(!built || (!strstr(asm_text, " LPGR ") && !strstr(asm_text, " RLLG ") && !strstr(asm_text, " RLL ")),
                  "S/390 on a z/Architecture CPU prints no z/Architecture-mode instruction");
            free(asm_text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(ctx);
        }
    }
    anvil_ctx_t *zarch = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    if (zarch) {
        anvil_ctx_set_cpu(zarch, ANVIL_CPU_ZARCH_Z900);
        CHECK(anvil_ctx_get_cpu_features(zarch) & ANVIL_FEATURE_ZARCH_64BIT, "z/Architecture on a z900 has 64-bit registers");
        CHECK(anvil_ctx_disable_feature(zarch, ANVIL_FEATURE_ZARCH_64BIT) == ANVIL_ERR_INVALID_ARG &&
                  (anvil_ctx_get_cpu_features(zarch) & ANVIL_FEATURE_ZARCH_64BIT),
              "z/Architecture mode never loses its 64-bit registers");
        CHECK(anvil_ctx_set_cpu_by_name(zarch, "z15+nomiscellaneous-extensions-3+no64bit") == ANVIL_ERR_INVALID_ARG && anvil_ctx_get_cpu(zarch) == ANVIL_CPU_ZARCH_Z900,
              "a CPU name disabling z/Architecture mode is refused before any part applies");
        anvil_ctx_destroy(zarch);
    }
    anvil_ctx_t *esa = anvil_ctx_create_for_target(ANVIL_ARCH_S390, NULL);
    if (esa) {
        anvil_ctx_set_cpu(esa, ANVIL_CPU_ZARCH_Z900);
        CHECK(anvil_ctx_disable_feature(esa, ANVIL_FEATURE_ZARCH_64BIT) == ANVIL_OK, "S/390 has no 64-bit mode feature to keep");
        anvil_ctx_destroy(esa);
    }
}

int main(void)
{
    test_systemz_stores_unmaterialized_byte_in_place();
    test_copy_across_register_files_is_refused();
    test_zarch_carry_and_widening_read_no_unmaterialized_constant();
    test_mainframe_bitcast_between_register_files();
    test_zarch_condition_code_across_reload();
    test_zarch_far_frame_address();
    test_s390_on_zarch_cpu();
    test_zarch_long_displacements_follow_cpu_model();
    test_mainframe_frame_allocation_separates_nested_calls();
    test_mainframe_far_parameter_entry();
    test_mainframe_materializes_call_values_before_bundle();
    test_mainframe_dynamic_alloca_updates_stack_chain();
    test_mainframe_narrow_loads_extend_exactly();
    test_mainframe_unsigned_divmod_and_not64_are_real();
    test_mainframe_numeric_conversions_use_target_isa();
    test_mainframe_phi_swap_uses_parallel_copy();
    test_zarch_shared_phi_literal_dominates_each_use();
    test_mainframe_fp_parameters_use_gpr_address_scratch();
    test_s390_call_bundles_layout_f64_and_mark_each_call();
    test_zarch_spilled_call_arguments_preserve_bundle();
    test_mainframe_rejects_malformed_call_bundle();
    test_mainframe_descriptors_model_real_variants();
    test_s370_lowers_i32_add_through_mvs_parameter_list();
    test_zarch_lowers_and_emits_64bit_hlasm();
    test_s370_constant_gep_index_does_not_create_64bit_gpr();
    test_s370_global_array_address_is_pointer_sized();
    test_s370_i64_constant_store_uses_big_endian_word_halves();
    test_hlasm_control_text_is_uppercase();
    test_fp_format_selection_is_target_honest();
    test_decimal_types_and_hlasm_constants_are_first_class();
    test_mainframe_emits_interleaved_block_ownership_correctly();
    test_mainframe_power_of_two_multiply_shifts();
    test_hlasm_names_are_unique_short_and_fit_the_line();
    test_s370_long_functions_branch_through_the_pool();
    test_mainframe_internal_labels_do_not_truncate();
    test_mainframe_string_literals_preserve_ir_bytes();
    test_mainframe_aggregates_by_value();
    test_mainframe_word_pairs();
    test_mainframe_immediates_follow_cpu_model();

    if (failures != 0) {
        fprintf(stderr, "%d mainframe MachineIR regression checks failed\n", failures);
        return 1;
    }

    printf("mainframe MachineIR regression checks passed\n");
    return 0;
}
