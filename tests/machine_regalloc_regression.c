/*
 * Regression tests for MachineIR and register allocation infrastructure.
 */

#include <anvil/anvil_analysis.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "asm_text.h"
#include "../src/machine/machine_internal.h"

static int failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

static void test_machine_ir_tracks_vregs_and_instructions(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_basic");
    CHECK(fn != NULL, "MachineIR function should be created");
    if (!fn) return;

    anvil_mir_vreg_t v0 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t v1 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t uses[] = { v0 };
    const anvil_mir_vreg_info_t *v0_info = anvil_mir_get_vreg_info(fn, v0);

    CHECK(v0 == 0, "first virtual register should be v0");
    CHECK(v1 == 1, "second virtual register should be v1");
    CHECK(v0_info != NULL, "default vreg should expose metadata");
    CHECK(v0_info && v0_info->reg_class == ANVIL_MIR_REG_GPR,
          "default vreg should use GPR class");
    CHECK(v0_info && v0_info->size_bits == 64,
          "default vreg should use 64-bit size");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v0, NULL, 0),
          "MachineIR should accept def-only instruction");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v1, uses, 1),
          "MachineIR should accept instruction uses");
    CHECK(anvil_mir_num_vregs(fn) == 2, "MachineIR should track vreg count");
    CHECK(anvil_mir_num_instrs(fn) == 2, "MachineIR should track instruction count");

    anvil_mir_func_destroy(fn);
}

static void test_strbuf_failure_is_sticky_and_detach_is_atomic(void)
{
    anvil_strbuf_t buffer;
    anvil_strbuf_init(&buffer);
    CHECK(buffer.data != NULL, "string buffer should initialize for failure test");
    if (!buffer.data) return;
    anvil_strbuf_append(&buffer, "prefix");
    buffer.failed = true; /* Deterministic fault injection after partial output. */
    anvil_strbuf_append(&buffer, "must-not-escape");
    size_t len = 123;
    char *detached = anvil_strbuf_detach(&buffer, &len);
    CHECK(detached == NULL && len == 0,
          "failed string buffer must not detach partial assembly");
    CHECK(buffer.data == NULL && buffer.len == 0 && buffer.cap == 0,
          "failed detach must release and reset the partial buffer");
}

static void test_machine_ir_tracks_blocks_and_branch_targets(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_blocks");
    CHECK(fn != NULL, "MachineIR function should be created for block test");
    if (!fn) return;

    CHECK(anvil_mir_num_blocks(fn) == 1,
          "MachineIR functions should start with an entry block");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t then_block = anvil_mir_add_block(fn, "then");
    anvil_mir_block_t else_block = anvil_mir_add_block(fn, "else");
    CHECK(entry != ANVIL_MIR_NO_BLOCK &&
          then_block != ANVIL_MIR_NO_BLOCK &&
          else_block != ANVIL_MIR_NO_BLOCK,
          "MachineIR blocks should be created");

    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    CHECK(anvil_mir_set_current_block(fn, entry),
          "entry block should be selectable");
    CHECK(anvil_mir_add_cond_branch(fn, cond, then_block, else_block),
          "MachineIR should add conditional branch with targets");

    CHECK(anvil_mir_set_current_block(fn, then_block),
          "then block should be selectable");
    CHECK(anvil_mir_add_branch(fn, else_block),
          "MachineIR should add unconditional branch with target");

    anvil_mir_block_info_t entry_info;
    anvil_mir_block_info_t then_info;
    CHECK(anvil_mir_get_block_info(fn, entry, &entry_info),
          "entry block info should be inspectable");
    CHECK(anvil_mir_get_block_info(fn, then_block, &then_info),
          "then block info should be inspectable");
    CHECK(entry_info.first_instr == 0 && entry_info.num_instrs == 1,
          "entry block should own its branch instruction");
    CHECK(then_info.first_instr == 1 && then_info.num_instrs == 1,
          "then block should own its branch instruction");

    anvil_mir_instr_info_t cond_br;
    anvil_mir_instr_info_t br;
    CHECK(anvil_mir_get_instr_info(fn, 0, &cond_br),
          "conditional branch should be inspectable");
    CHECK(anvil_mir_get_instr_info(fn, 1, &br),
          "unconditional branch should be inspectable");
    CHECK(cond_br.block == entry && cond_br.true_block == then_block &&
          cond_br.false_block == else_block && cond_br.num_uses == 1,
          "conditional branch should preserve block, targets, and condition");
    CHECK(br.block == then_block && br.true_block == else_block &&
          br.false_block == ANVIL_MIR_NO_BLOCK,
          "unconditional branch should preserve block and target");

    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_accepts_valid_function(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_verify_valid");
    CHECK(fn != NULL, "MachineIR function should be created for verifier test");
    if (!fn) return;

    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t ret_uses[] = { value };
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 7),
          "valid verifier function should define a value");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG,
                              ret_uses, 1),
          "valid verifier function should terminate");

    char error[128] = { 0 };
    CHECK(anvil_mir_verify(fn, error, sizeof(error)),
          "MachineIR verifier should accept a valid function");
    CHECK(error[0] == '\0',
          "MachineIR verifier should not leave an error for valid MIR");

    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_rejects_unterminated_blocks(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_verify_unterminated");
    CHECK(fn != NULL, "MachineIR function should be created for unterminated verifier test");
    if (!fn) return;

    anvil_mir_vreg_t value = anvil_mir_add_vreg(fn);
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 1),
          "unterminated verifier test should define a value");

    char error[128] = { 0 };
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)),
          "MachineIR verifier should reject a non-empty block without terminator");
    CHECK(strstr(error, "terminator") != NULL,
          "MachineIR verifier should explain missing terminator");

    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_rejects_register_class_mismatch(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_verify_class_mismatch");
    CHECK(fn != NULL, "MachineIR function should be created for class mismatch verifier test");
    if (!fn) return;

    anvil_mir_vreg_t g0 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t f0 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_vreg_t dst = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t uses[] = { g0, f0 };
    anvil_mir_vreg_t ret_uses[] = { dst };

    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, g0, 1),
          "class mismatch verifier test should define GPR input");
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, f0, 2),
          "class mismatch verifier test should define FPR input");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, dst, uses, 2),
          "class mismatch verifier test should add mismatched operands");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG,
                              ret_uses, 1),
          "class mismatch verifier test should terminate");

    char error[128] = { 0 };
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)),
          "MachineIR verifier should reject mismatched register classes");
    CHECK(strstr(error, "class") != NULL,
          "MachineIR verifier should explain register class mismatches");

    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_rejects_use_before_def(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_use_before_def");
    anvil_mir_vreg_t value = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t uses[] = { value };
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, uses, 1),
          "use-before-def test should build malformed MIR");
    char error[160] = { 0 };
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "before definite assignment") != NULL,
          "verifier must diagnose same-block use before definition");
    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_tracks_definitions_across_diamond(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_def_diamond");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t left = anvil_mir_add_block(fn, "left");
    anvil_mir_block_t right = anvil_mir_add_block(fn, "right");
    anvil_mir_block_t merge = anvil_mir_add_block(fn, "merge");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    CHECK(anvil_mir_set_current_block(fn, entry) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1) &&
          anvil_mir_add_cond_branch(fn, cond, left, right),
          "diamond entry should be valid");
    CHECK(anvil_mir_set_current_block(fn, left) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 7) &&
          anvil_mir_add_branch(fn, merge),
          "diamond left should define the merged value");
    CHECK(anvil_mir_set_current_block(fn, right) &&
          anvil_mir_add_branch(fn, merge),
          "diamond right should omit the merged definition");
    anvil_mir_vreg_t uses[] = { value };
    CHECK(anvil_mir_set_current_block(fn, merge) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, uses, 1),
          "diamond merge should use the conditional definition");
    char error[160] = { 0 };
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "before definite assignment") != NULL,
          "definition on only one diamond arm must not be definite at merge");

    CHECK(anvil_mir_set_current_block(fn, right),
          "diamond right should be selectable for repair");
    /* Insertion after its terminator is deliberately impossible to repair in
       place; build a second graph to prove multiple edge definitions. */
    anvil_mir_func_destroy(fn);

    fn = anvil_mir_func_create("mir_parallel_defs_diamond");
    entry = anvil_mir_current_block(fn);
    left = anvil_mir_add_block(fn, "left");
    right = anvil_mir_add_block(fn, "right");
    merge = anvil_mir_add_block(fn, "merge");
    cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_set_current_block(fn, entry);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1);
    anvil_mir_add_cond_branch(fn, cond, left, right);
    anvil_mir_set_current_block(fn, left);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 7);
    anvil_mir_add_branch(fn, merge);
    anvil_mir_set_current_block(fn, right);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 9);
    anvil_mir_add_branch(fn, merge);
    uses[0] = value;
    anvil_mir_set_current_block(fn, merge);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, uses, 1);
    CHECK(anvil_mir_verify(fn, error, sizeof(error)),
          "multiple PHI-edge-style definitions on all paths must be accepted");
    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_rejects_unreachable_and_width_mismatch(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_unreachable");
    anvil_mir_block_t dead = anvil_mir_add_block(fn, "dead");
    anvil_mir_set_current_block(fn, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_set_current_block(fn, dead);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    char error[160] = { 0 };
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "unreachable") != NULL,
          "verifier must reject unreachable MIR blocks");
    anvil_mir_func_destroy(fn);

    fn = anvil_mir_func_create("mir_width_mismatch");
    anvil_mir_vreg_t i32 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t i64 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t copy_use[] = { i32 };
    anvil_mir_vreg_t ret_use[] = { i64 };
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, i32, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, i64, copy_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_use, 1);
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "mismatch") != NULL,
          "verifier must reject same-class copies with unequal widths");
    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_handles_loops_and_rejects_other(void)
{
    char error[160] = { 0 };
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_invalid_loop_def");
    anvil_mir_block_t header = anvil_mir_add_block(fn, "header");
    anvil_mir_block_t body = anvil_mir_add_block(fn, "body");
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(
        fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_set_current_block(fn, 0);
    anvil_mir_add_branch(fn, header);
    anvil_mir_set_current_block(fn, header);
    anvil_mir_vreg_t value_use[] = { value };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE,
                        ANVIL_MIR_NO_VREG, value_use, 1);
    anvil_mir_add_branch(fn, body);
    anvil_mir_set_current_block(fn, body);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 1);
    anvil_mir_add_branch(fn, header);
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "before definite assignment") != NULL,
          "a backedge definition must not satisfy the loop entry path");
    anvil_mir_func_destroy(fn);

    fn = anvil_mir_func_create("mir_valid_loop_phi_cycle");
    header = anvil_mir_add_block(fn, "header");
    body = anvil_mir_add_block(fn, "body");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t temp = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_set_current_block(fn, 0);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 1);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, b, 2);
    anvil_mir_add_branch(fn, header);
    anvil_mir_set_current_block(fn, header);
    anvil_mir_vreg_t live[] = { a, b };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE,
                        ANVIL_MIR_NO_VREG, live, 2);
    anvil_mir_add_branch(fn, body);
    anvil_mir_set_current_block(fn, body);
    anvil_mir_vreg_t use_a[] = { a };
    anvil_mir_vreg_t use_b[] = { b };
    anvil_mir_vreg_t use_temp[] = { temp };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, temp, use_a, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, a, use_b, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, b, use_temp, 1);
    anvil_mir_add_branch(fn, header);
    CHECK(anvil_mir_verify(fn, error, sizeof(error)),
          "loop-carried parallel-copy cycles with entry definitions are valid");
    anvil_mir_func_destroy(fn);

    fn = anvil_mir_func_create("mir_reject_invalid_opcode");
    value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 1);
    value_use[0] = value;
    anvil_mir_add_instr(fn, (anvil_mir_opcode_t)UINT32_MAX,
                        ANVIL_MIR_NO_VREG, value_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                        ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "invalid opcode") != NULL,
          "generic verifier must reject opcodes outside the formal enum");
    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_verifier_models_liveins_and_abi_bundles(void)
{
    char error[192] = { 0 };
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_fixed_not_livein");
    anvil_mir_vreg_t result = anvil_mir_add_vreg_ex(
        fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_set_fixed_reg(fn, result, 0);
    anvil_mir_vreg_t result_use[] = { result };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE,
                        ANVIL_MIR_NO_VREG, result_use, 1);
    anvil_mir_add_call(fn, result, NULL, 0, "callee", ANVIL_CC_CDECL,
                       false, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                        ANVIL_MIR_NO_VREG, result_use, 1);
    CHECK(!anvil_mir_verify(fn, error, sizeof(error)) &&
          strstr(error, "before definite assignment") != NULL,
          "a fixed call result must not be treated as an ABI live-in");
    anvil_mir_func_destroy(fn);

    fn = anvil_mir_func_create("mir_explicit_livein");
    result = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_set_fixed_reg(fn, result, 0);
    anvil_mir_set_live_in(fn, result, true);
    result_use[0] = result;
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                        ANVIL_MIR_NO_VREG, result_use, 1);
    CHECK(anvil_mir_verify(fn, error, sizeof(error)),
          "an explicitly marked ABI input must be definite at entry");
    anvil_mir_func_destroy(fn);

    fn = anvil_mir_func_create("mir_multi_result_bundle");
    anvil_mir_vreg_t lo = anvil_mir_add_vreg_ex(
        fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t hi = anvil_mir_add_vreg_ex(
        fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_set_fixed_reg(fn, lo, 0);
    anvil_mir_set_fixed_reg(fn, hi, 1);
    anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "pair_result",
                       ANVIL_CC_CDECL, false, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_CALL_RESULT, lo, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_CALL_RESULT, hi, NULL, 0);
    anvil_mir_vreg_t pair_uses[] = { lo, hi };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE,
                        ANVIL_MIR_NO_VREG, pair_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET_VALUE_PART,
                        ANVIL_MIR_NO_VREG, result_use, 1);
    anvil_mir_vreg_t hi_use[] = { hi };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET_VALUE_PART,
                        ANVIL_MIR_NO_VREG, hi_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                        ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(anvil_mir_verify(fn, error, sizeof(error)),
          "contiguous multi-part call-result and return bundles must verify");
    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_coalesces_redundant_nonfixed_copies(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_copy_coalesce");
    CHECK(fn != NULL, "MachineIR function should be created for copy coalescing");
    if (!fn) return;

    anvil_mir_vreg_t src = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t dst = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t copy_uses[] = { src };
    anvil_mir_vreg_t add_uses[] = { dst, src };
    anvil_mir_vreg_t ret_uses[] = { sum };

    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, src, 3),
          "copy coalescing should define source");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, dst, copy_uses, 1),
          "copy coalescing should add redundant copy");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add_uses, 2),
          "copy coalescing should consume copied value");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG,
                              ret_uses, 1),
          "copy coalescing test should terminate");

    CHECK(anvil_mir_coalesce_copies(fn),
          "MachineIR copy coalescing pass should run");

    CHECK(anvil_mir_num_instrs(fn) == 3,
          "redundant copy should be physically removed, not changed to OTHER");
    CHECK(anvil_mir_get_instr_use(fn, 1, 0) == src,
          "coalescing should rewrite dst uses to source vreg");
    CHECK(anvil_mir_get_instr_use(fn, 1, 1) == src,
          "coalescing should preserve existing source uses");

    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_coalescing_preserves_fixed_register_copies(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_copy_fixed");
    CHECK(fn != NULL, "MachineIR function should be created for fixed copy coalescing");
    if (!fn) return;

    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t local = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t copy_uses[] = { fixed };
    anvil_mir_vreg_t ret_uses[] = { local };

    CHECK(anvil_mir_set_fixed_reg(fn, fixed, 0),
          "fixed copy source should use ABI register");
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, fixed, 11),
          "fixed copy test should define source");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, local, copy_uses, 1),
          "fixed copy test should add ABI copy");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG,
                              ret_uses, 1),
          "fixed copy test should terminate");

    CHECK(anvil_mir_coalesce_copies(fn),
          "MachineIR copy coalescing pass should inspect fixed copies");

    anvil_mir_instr_info_t copy_info;
    CHECK(anvil_mir_get_instr_info(fn, 1, &copy_info),
          "fixed copy instruction should remain inspectable");
    CHECK(copy_info.op == ANVIL_MIR_OP_COPY &&
          copy_info.def == local &&
          copy_info.num_uses == 1 &&
          anvil_mir_get_instr_use(fn, 1, 0) == fixed,
          "coalescing should preserve copies from fixed ABI registers");

    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_coalescing_does_not_cross_nondominating_blocks(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_copy_diamond");
    CHECK(fn != NULL, "MachineIR function should be created for diamond coalescing");
    if (!fn) return;

    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t left = anvil_mir_add_block(fn, "left");
    anvil_mir_block_t right = anvil_mir_add_block(fn, "right");
    anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t src = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t dst = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);

    CHECK(anvil_mir_set_current_block(fn, entry),
          "diamond entry block should be selectable");
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1),
          "diamond should define its condition");
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, src, 7),
          "diamond should define the copy source");
    CHECK(anvil_mir_add_cond_branch(fn, cond, left, right),
          "diamond entry should branch to both arms");

    CHECK(anvil_mir_set_current_block(fn, left),
          "diamond left block should be selectable");
    anvil_mir_vreg_t copy_uses[] = { src };
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, dst, copy_uses, 1),
          "diamond left arm should define the copy destination");
    CHECK(anvil_mir_add_branch(fn, exit),
          "diamond left arm should reach exit");

    CHECK(anvil_mir_set_current_block(fn, right),
          "diamond right block should be selectable");
    anvil_mir_vreg_t add_uses[] = { dst, src };
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add_uses, 2),
          "diamond right arm should contain the nondominated destination use");
    CHECK(anvil_mir_add_branch(fn, exit),
          "diamond right arm should reach exit");

    CHECK(anvil_mir_set_current_block(fn, exit),
          "diamond exit block should be selectable");
    anvil_mir_vreg_t ret_uses[] = { src };
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG,
                              ret_uses, 1),
          "diamond exit should terminate");

    CHECK(anvil_mir_coalesce_copies(fn),
          "MachineIR coalescing should inspect a diamond CFG");

    anvil_mir_instr_info_t copy_info;
    CHECK(anvil_mir_get_instr_info(fn, 3, &copy_info),
          "diamond copy should remain inspectable");
    CHECK(copy_info.op == ANVIL_MIR_OP_COPY,
          "coalescing must retain a copy with a use outside its block");
    CHECK(anvil_mir_get_instr_use(fn, 5, 0) == dst,
          "coalescing must not rewrite a use the copy does not dominate");

    anvil_mir_func_destroy(fn);
}

static void test_linear_scan_allocates_register_classes_independently(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_classes");
    CHECK(fn != NULL, "MachineIR function should be created for class test");
    if (!fn) return;

    anvil_mir_vreg_t g0 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t f0 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_vreg_t both[] = { g0, f0 };

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, g0, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f0, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, both, 2);

    anvil_regalloc_class_config_t configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = NULL },
        { .reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 1, .phys_regs = NULL },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 2),
          "class-aware linear scan should allocate mixed register banks");
    CHECK(anvil_mir_num_spills(fn) == 0,
          "one GPR and one FPR should not compete for the same physical register");

    const anvil_regalloc_assignment_t *g_assignment =
        anvil_mir_get_assignment(fn, g0);
    const anvil_regalloc_assignment_t *f_assignment =
        anvil_mir_get_assignment(fn, f0);
    CHECK(g_assignment != NULL && f_assignment != NULL,
          "class-aware allocation should produce assignments");
    CHECK(g_assignment && g_assignment->reg_class == ANVIL_MIR_REG_GPR,
          "GPR vreg assignment should preserve class");
    CHECK(f_assignment && f_assignment->reg_class == ANVIL_MIR_REG_FPR,
          "FPR vreg assignment should preserve class");
    CHECK(g_assignment && !g_assignment->spilled && g_assignment->phys_reg == 0,
          "GPR vreg should use GPR physical register 0");
    CHECK(f_assignment && !f_assignment->spilled && f_assignment->phys_reg == 0,
          "FPR vreg should use FPR physical register 0");

    anvil_mir_func_destroy(fn);
}

static bool any_scale_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    (void)user; (void)disp; (void)access_bits;
    return extend == ANVIL_MIR_INDEX_PLAIN && (scale == 0 || scale == 1 || scale == 2 || scale == 4 || scale == 8);
}

/* A target whose addresses also extend a 32-bit index. */
static bool extending_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    (void)user; (void)disp; (void)access_bits; (void)extend;
    return scale == 1 || scale == 4;
}

/* base + sext(i32) * 4 folds with the extension where the target allows it
 * (the SEXT goes too) and keeps the extension where it does not. */
static void test_address_folding_absorbs_index_extension(void)
{
    for (int extending = 0; extending < 2; extending++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_fold_extended_index");
        anvil_mir_vreg_t base = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t narrow = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 32, true);
        anvil_mir_vreg_t wide = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 64, true);
        anvil_mir_vreg_t two = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t scaled = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 32, true);
        anvil_mir_vreg_t narrow_use[] = { narrow }, shl_uses[] = { wide, two }, add_uses[] = { base, scaled };
        anvil_mir_vreg_t load_uses[] = { address }, ret_uses[] = { value };
        CHECK(anvil_mir_set_fixed_reg(fn, base, 0) && anvil_mir_set_live_in(fn, base, true) && anvil_mir_set_fixed_reg(fn, narrow, 1) &&
                  anvil_mir_set_live_in(fn, narrow, true) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_SEXT, wide, narrow_use, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, two, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_SHL, scaled, shl_uses, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address, add_uses, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value, load_uses, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_uses, 1),
              "extended-index address should build");
        CHECK(anvil_mir_fold_address_arithmetic(fn, extending ? extending_mode : any_scale_mode, NULL), "address folding should run");
        char error[192] = { 0 };
        CHECK(anvil_mir_verify(fn, error, sizeof(error)), "folded MachineIR should verify");
        anvil_mir_instr_info_t load = {0};
        bool sext_left = false;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info))
                continue;
            if (info.op == ANVIL_MIR_OP_LOAD) {
                load = info;
                CHECK(anvil_mir_get_instr_use(fn, i, 1) == (extending ? narrow : wide), "the index is the narrow value only when it extends in place");
            }
            sext_left |= info.op == ANVIL_MIR_OP_SEXT;
        }
        CHECK(load.index_scale == 4, "the shift folds as scale 4");
        CHECK(load.index_extend == (extending ? ANVIL_MIR_INDEX_SEXT32 : ANVIL_MIR_INDEX_PLAIN), "the extension is recorded on the access");
        CHECK(sext_left == !extending, "the absorbed SEXT is deleted");
        anvil_mir_func_destroy(fn);
    }
}

/* Two accesses scale one index by separately built constants: local CSE
 * merges the scalings (equal constants, either operand order), and address
 * folding still gives each access the scaled index and drops the shared
 * arithmetic. */
static void test_shared_scaled_index_folds_after_cse(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_shared_scale");
    anvil_mir_vreg_t first = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t second = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t incoming = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), index = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t incoming_use[] = { incoming };
    anvil_mir_vreg_t eight_a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), eight_b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t scaled_a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), scaled_b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t address_a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), address_b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t value_a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), value_b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t mul_a[] = { index, eight_a }, mul_b[] = { eight_b, index };
    anvil_mir_vreg_t add_a[] = { first, scaled_a }, add_b[] = { second, scaled_b };
    anvil_mir_vreg_t load_a[] = { address_a }, load_b[] = { address_b }, sum_uses[] = { value_a, value_b }, ret_uses[] = { sum };
    CHECK(anvil_mir_set_fixed_reg(fn, first, 0) && anvil_mir_set_live_in(fn, first, true) && anvil_mir_set_fixed_reg(fn, second, 1) &&
              anvil_mir_set_live_in(fn, second, true) && anvil_mir_set_fixed_reg(fn, incoming, 2) && anvil_mir_set_live_in(fn, incoming, true) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, index, incoming_use, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, eight_a, 8) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, scaled_a, mul_a, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address_a, add_a, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value_a, load_a, 1) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, eight_b, 8) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, scaled_b, mul_b, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address_b, add_b, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value_b, load_b, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, sum_uses, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_uses, 1),
          "shared-scale accesses should build");
    CHECK(anvil_mir_local_cse(fn), "local CSE should run");
    size_t multiplies = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        multiplies += anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_MUL;
    }
    CHECK(multiplies == 1, "local CSE merges index * 8 and 8 * index built from distinct constants");
    CHECK(anvil_mir_fold_address_arithmetic(fn, any_scale_mode, NULL), "address folding should run");
    char error[192] = { 0 };
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "folded MachineIR should verify");
    size_t scaled_loads = 0, left = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(fn, i, &info))
            continue;
        scaled_loads += info.op == ANVIL_MIR_OP_LOAD && info.index_scale == 8 && anvil_mir_get_instr_use(fn, i, 1) == index;
        left += info.op == ANVIL_MIR_OP_MUL || (info.op == ANVIL_MIR_OP_COPY && anvil_mir_get_instr_use(fn, i, 0) != incoming);
    }
    CHECK(scaled_loads == 2, "both accesses read the index scaled by 8");
    CHECK(left == 0, "the shared scaling and its copy go");
    anvil_mir_func_destroy(fn);
}

static void test_address_arithmetic_folds_into_accesses(void)
{
    for (int redefine = 0; redefine < 2; redefine++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_fold_address");
        anvil_mir_vreg_t base = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t index = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t eight = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t scaled = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t mul_uses[] = { index, eight }, add_uses[] = { base, scaled }, load_uses[] = { address };
        anvil_mir_vreg_t store_uses[] = { value, address }, ret_uses[] = { value };
        CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, base, 4096) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, index, 3) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, eight, 8) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, scaled, mul_uses, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address, add_uses, 2), "address arithmetic should build");
        /* A second definition of the index between the arithmetic and the
         * access must keep the arithmetic. */
        if (redefine)
            CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, index, 9), "index redefinition should build");
        CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value, load_uses, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_uses, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_uses, 1), "accesses should build");
        size_t before = anvil_mir_num_instrs(fn);
        CHECK(anvil_mir_fold_address_arithmetic(fn, any_scale_mode, NULL), "address folding should run");
        char error[192] = { 0 };
        CHECK(anvil_mir_verify(fn, error, sizeof(error)), "folded MachineIR should verify");
        size_t loads = 0, folded = 0, plain = 0;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info) || (info.op != ANVIL_MIR_OP_LOAD && info.op != ANVIL_MIR_OP_STORE))
                continue;
            loads++;
            folded += info.index_scale == 8;
            plain += info.index_scale == 1;
        }
        if (redefine) {
            /* The scaled product was computed before the redefinition, so
             * base + product (scale 1) is still exact. */
            CHECK(folded == 0 && plain == 2 && anvil_mir_num_instrs(fn) == before - 1,
                  "a redefined index is not read later; the scaled product is used instead");
        } else {
            CHECK(loads == 2 && folded == 2, "both accesses through the address take base + index * 8");
            CHECK(anvil_mir_num_instrs(fn) == before - 3, "the ADD, the MUL and its constant are deleted");
        }
        anvil_mir_func_destroy(fn);
    }
}

/* A target whose indexed forms take no displacement (base + disp does). */
static bool no_displacement_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    return (scale == 0 || disp == 0) && any_scale_mode(user, scale, disp, access_bits, extend);
}

/* load (p + 16) + i * 8: where the indexed form takes a displacement, the
 * access reads p + i * 8 + 16 and the ADD of 16 goes; elsewhere it stays
 * the base. */
static void test_address_offset_joins_displacement(void)
{
    for (int with_displacement = 0; with_displacement < 2; with_displacement++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_address_offset");
        anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), sixteen = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t shifted = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), index = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t eight = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), scaled = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t offset_uses[] = { p, sixteen }, mul_uses[] = { index, eight }, add_uses[] = { shifted, scaled }, load_uses[] = { address };
        anvil_mir_vreg_t ret_uses[] = { value };
        CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, p, 4096) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, sixteen, 16) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, shifted, offset_uses, 2) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, index, 3) &&
                  anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, eight, 8) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MUL, scaled, mul_uses, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address, add_uses, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value, load_uses, 1) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_uses, 1),
              "offset address arithmetic should build");
        CHECK(anvil_mir_fold_address_arithmetic(fn, with_displacement ? any_scale_mode : no_displacement_mode, NULL), "address folding should run");
        char error[192] = { 0 };
        CHECK(anvil_mir_verify(fn, error, sizeof(error)), "folded MachineIR should verify");
        bool found = false;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info) || info.op != ANVIL_MIR_OP_LOAD)
                continue;
            found = true;
            anvil_mir_vreg_t base = anvil_mir_get_instr_use(fn, i, 0);
            if (with_displacement)
                CHECK(info.index_scale == 8 && base == p && info.has_imm && info.imm == 16, "the constant addend joins the displacement");
            else
                CHECK(info.index_scale == 8 && base == shifted && (!info.has_imm || info.imm == 0), "without a displacement form p + 16 stays the base");
        }
        CHECK(found, "the load should remain");
        anvil_mir_func_destroy(fn);
    }
}

/* store a to base + (i << 1) and b to a copy of that address + 1 (CSE
 * merging the address arithmetic of out[2 * i] and out[2 * i + 1]).  Where
 * the indexed form takes the displacement both stores read base + i * 2
 * and the shift, the add and the copy go; where it takes none, neither
 * store folds (folding one would keep the arithmetic for the other); a
 * constant added and shared through a copy stays the address the stores
 * displace, not an index register. */
static void test_address_folds_through_copies(void)
{
    for (int shape = 0; shape < 3; shape++) {
        bool constant = shape == 2;
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_address_copy");
        anvil_mir_vreg_t base = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), index = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t amount = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), scaled = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), copy = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t shl_uses[] = { index, amount }, add_uses[] = { base, scaled }, copy_uses[] = { address };
        anvil_mir_vreg_t first[] = { a, address }, second[] = { b, copy };
        bool built = anvil_mir_set_fixed_reg(fn, base, 0) && anvil_mir_set_live_in(fn, base, true) && anvil_mir_set_fixed_reg(fn, index, 1) &&
                     anvil_mir_set_live_in(fn, index, true) && anvil_mir_set_fixed_reg(fn, a, 2) && anvil_mir_set_live_in(fn, a, true) &&
                     anvil_mir_set_fixed_reg(fn, b, 3) && anvil_mir_set_live_in(fn, b, true) &&
                     anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, amount, constant ? 16 : 1);
        if (constant)
            add_uses[1] = amount;
        else
            built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SHL, scaled, shl_uses, 2);
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address, add_uses, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, copy, copy_uses, 1) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, first, 2) &&
                anvil_mir_add_instr_imm_uses(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, second, 2, 1) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        CHECK(built, "stores through an address and its copy should build");
        CHECK(anvil_mir_fold_address_arithmetic(fn, shape == 1 ? no_displacement_mode : any_scale_mode, NULL), "address folding should run");
        char error[192] = { 0 };
        CHECK(anvil_mir_verify(fn, error, sizeof(error)), "folded MachineIR should verify");
        size_t folded = 0, arithmetic = 0;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info))
                continue;
            folded += info.op == ANVIL_MIR_OP_STORE && info.index_scale == 2 && anvil_mir_get_instr_use(fn, i, 1) == base &&
                      anvil_mir_get_instr_use(fn, i, 2) == index;
            folded += info.op == ANVIL_MIR_OP_STORE && info.index_scale == 1;
            arithmetic += info.op == ANVIL_MIR_OP_SHL || info.op == ANVIL_MIR_OP_ADD || info.op == ANVIL_MIR_OP_COPY;
        }
        if (shape == 0)
            CHECK(folded == 2 && arithmetic == 0, "both stores read base + index * 2 and the arithmetic goes");
        else if (shape == 1)
            CHECK(folded == 0 && arithmetic == 3, "with no displacement in the indexed form neither store folds");
        else
            CHECK(folded == 0 && arithmetic == 2, "a constant shared through a copy stays the stores' address");
        anvil_mir_func_destroy(fn);
    }
}

static void test_local_cse_reuses_pure_values_until_redefinition(void)
{
    for (int redefine = 0; redefine < 2; redefine++) {
        /* x is computed (an extension of a constant would fold). */
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_local_cse");
        anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 64, true);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 64, true);
        anvil_mir_vreg_t x_use[] = { x }, both[] = { a, b }, pp[] = { p, p }, xp[] = { x, p };
        CHECK(anvil_mir_set_live_in(fn, p, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, x, pp, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_SEXT, a, x_use, 1),
              "first extension should build");
        if (redefine)
            CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, x, xp, 2), "redefinition should build");
        CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_SEXT, b, x_use, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, both, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0), "second extension should build");
        CHECK(anvil_mir_local_cse(fn), "local CSE should run");
        anvil_mir_instr_info_t second;
        CHECK(anvil_mir_get_instr_info(fn, redefine ? 3 : 2, &second), "second extension should be inspectable");
        if (redefine)
            CHECK(second.op == ANVIL_MIR_OP_SEXT, "a redefined operand forbids reuse");
        else
            CHECK(second.op == ANVIL_MIR_OP_COPY && anvil_mir_get_instr_use(fn, 2, 0) == a, "the repeated extension copies the first");
        anvil_mir_func_destroy(fn);
    }
}

/* a = 7; x = p + a; b = 7; y = x + b: the second 7 reads the first's
 * register (one MOV goes), unless a clobber comes between, b is copied, is
 * of another width or is registerless. */
typedef enum { MERGE_PLAIN, MERGE_CLOBBER, MERGE_COPIED, MERGE_WIDER, MERGE_REGISTERLESS } merge_case_t;

static void test_block_constants_merge(void)
{
    for (int kind = MERGE_PLAIN; kind <= MERGE_REGISTERLESS; kind++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_block_constants");
        anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, kind == MERGE_WIDER ? 64 : 32);
        anvil_mir_vreg_t y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t pa[] = { p, a }, xb[] = { x, kind == MERGE_COPIED ? c : b }, b_use[] = { b }, y_use[] = { y };
        bool ok = anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, p, 100) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 7) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, x, pa, 2) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, b, 7);
        if (kind == MERGE_CLOBBER)
            ok = ok && anvil_mir_set_instr_clobbers(fn, 2, ANVIL_MIR_REG_GPR, 1);
        if (kind == MERGE_COPIED)
            ok = ok && anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, c, b_use, 1);
        if (kind == MERGE_WIDER)
            ok = ok && anvil_mir_add_instr(fn, ANVIL_MIR_OP_TRUNC, c, b_use, 1) && (xb[1] = c, true);
        if (kind == MERGE_REGISTERLESS)
            ok = ok && anvil_mir_set_registerless(fn, b, true);
        ok = ok && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, y, xb, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, y_use, 1);
        CHECK(ok, "block-constant MIR should build");
        size_t before = anvil_mir_num_instrs(fn);
        char error[256] = { 0 };
        bool valid = anvil_mir_merge_block_constants(fn) && anvil_mir_verify(fn, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "kind %d: %s\n", kind, error);
        CHECK(valid, "merging block constants should keep valid MachineIR");
        bool merged = anvil_mir_num_instrs(fn) == before - 1;
        if (kind == MERGE_PLAIN)
            CHECK(merged && anvil_mir_get_instr_use(fn, 3, 1) == a, "the second constant reads the first's register");
        else
            CHECK(!merged, "a clobber, a copy, another width or a registerless constant keeps its own MOV");
        anvil_mir_func_destroy(fn);
    }
}

/* Pure values nothing reads go before allocation, with what only they read
 * (a call's unused result copied out of its register, a sum of it); the
 * call and a value a store reads stay. */
static void test_dead_values_removed(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_dead_values");
    anvil_mir_vreg_t result = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t copied = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t kept = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t result_use[] = { result }, sum_uses[] = { copied, one }, store_uses[] = { kept, address };
    CHECK(anvil_mir_set_fixed_reg(fn, result, 0) && anvil_mir_add_call(fn, result, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, copied, result_use, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, sum_uses, 2) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, address, 4096) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, kept, 7) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_uses, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "dead-value MIR should build");
    char error[256] = { 0 };
    CHECK(anvil_mir_optimize_before_allocation(fn, NULL, NULL, NULL) && anvil_mir_verify(fn, error, sizeof(error)), "dead values should go, leaving valid MachineIR");
    bool call = false, copy = false, add = false, store = false;
    anvil_mir_instr_info_t info;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn) && anvil_mir_get_instr_info(fn, i, &info); i++) {
        call |= info.op == ANVIL_MIR_OP_CALL;
        copy |= info.op == ANVIL_MIR_OP_COPY;
        add |= info.op == ANVIL_MIR_OP_ADD;
        store |= info.op == ANVIL_MIR_OP_STORE;
    }
    CHECK(call && store && !copy && !add, "the unused copy and sum go; the call and the store stay");
    anvil_mir_func_destroy(fn);
}

/* Reads that cannot fault go like pure values when nothing reads them: an
 * incoming stack argument, and a plain load within a frame slot (a local
 * one or one over the incoming area).  A volatile load, one past the
 * slot's end and one through an address with a second definition stay. */
static void test_dead_reads_removed(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_dead_reads");
    int local = anvil_mir_add_frame_slot(fn, 16, 8), incoming = anvil_mir_add_incoming_slot(fn, 8, 8, 16);
    anvil_mir_vreg_t argument = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t local_address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t incoming_address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t twice = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t loads[6];
    for (size_t i = 0; i < 6; i++)
        loads[i] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t local_use[] = {local_address}, incoming_use[] = {incoming_address}, twice_use[] = {twice};
    anvil_memory_access_t observed = {.is_volatile = true};
    bool built = local >= 0 && incoming >= 0 && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, argument, 0) &&
                 anvil_mir_add_frame_addr(fn, local_address, local) && anvil_mir_add_frame_addr(fn, incoming_address, incoming) &&
                 anvil_mir_add_frame_addr(fn, twice, local) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, twice, 4096) &&
                 anvil_mir_add_instr_imm_uses(fn, ANVIL_MIR_OP_LOAD, loads[0], local_use, 1, 8) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, loads[1], incoming_use, 1) &&
                 anvil_mir_add_instr_imm_uses(fn, ANVIL_MIR_OP_LOAD, loads[2], local_use, 1, 12) &&
                 anvil_mir_add_instr_imm_uses(fn, ANVIL_MIR_OP_LOAD, loads[3], incoming_use, 1, -8) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, loads[4], twice_use, 1);
    size_t volatile_at = anvil_mir_num_instrs(fn);
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, loads[5], local_use, 1) && anvil_mir_annotate_memory(fn, volatile_at, &observed) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(built, "dead-read MIR should build");
    char error[256] = {0};
    CHECK(anvil_mir_optimize_before_allocation(fn, NULL, NULL, NULL) && anvil_mir_verify(fn, error, sizeof(error)), "dead reads should go, leaving valid MachineIR");
    bool defined[6] = {false}, incoming_read = false;
    anvil_mir_instr_info_t info;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn) && anvil_mir_get_instr_info(fn, i, &info); i++) {
        incoming_read |= info.op == ANVIL_MIR_OP_INCOMING_STACK_ARG;
        for (size_t l = 0; l < 6; l++)
            defined[l] |= info.op == ANVIL_MIR_OP_LOAD && info.def == loads[l];
    }
    CHECK(!incoming_read && !defined[0] && !defined[1], "the unread incoming argument and the in-bounds frame loads go");
    CHECK(defined[2] && defined[3] && defined[4] && defined[5], "loads past a slot, through a redefined address or volatile stay");
    anvil_mir_func_destroy(fn);
}

/* Extending or truncating a constant known in the block is a MOV of the
 * converted constant: its users may take it as an immediate again. */
static void test_local_cse_folds_conversions_of_constants(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_constant_conversions");
    anvil_mir_vreg_t byte = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 8, true);
    anvil_mir_vreg_t sext = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 32, true);
    anvil_mir_vreg_t zext = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t wide = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t trunc = anvil_mir_add_vreg_typed(fn, ANVIL_MIR_REG_GPR, 8, false);
    anvil_mir_vreg_t byte_use[] = { byte }, wide_use[] = { wide }, all[] = { sext, zext, trunc };
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, byte, -2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SEXT, sext, byte_use, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ZEXT, zext, byte_use, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, wide, 0x1234) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_TRUNC, trunc, wide_use, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, all, 3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "constant conversions should build");
    CHECK(anvil_mir_local_cse(fn), "local CSE should run");
    anvil_mir_instr_info_t s1, z1, t1;
    CHECK(anvil_mir_get_instr_info(fn, 1, &s1) && anvil_mir_get_instr_info(fn, 2, &z1) && anvil_mir_get_instr_info(fn, 4, &t1),
          "the conversions should be inspectable");
    CHECK(s1.op == ANVIL_MIR_OP_MOV && s1.imm == -2, "SEXT of -2 (8 bits) is -2");
    CHECK(z1.op == ANVIL_MIR_OP_MOV && z1.imm == 254, "ZEXT of -2 (8 bits) is 254");
    CHECK(t1.op == ANVIL_MIR_OP_MOV && t1.imm == 0x34, "TRUNC of 0x1234 to 8 bits is 0x34");
    anvil_mir_func_destroy(fn);
}

static void test_loop_tests_rotate_and_phi_copies_retarget(void)
{
    /* entry: i = 0; br cond.  cond: c = i < n; br c body, done.
     * body: t = i + 1; i = COPY t; br cond.  done: ret i */
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_rotate");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t cond = anvil_mir_add_block(fn, "cond");
    anvil_mir_block_t body = anvil_mir_add_block(fn, "body");
    anvil_mir_block_t done = anvil_mir_add_block(fn, "done");
    anvil_mir_vreg_t i = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t t = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t cmp_uses[] = { i, n }, add_uses[] = { i, one }, copy_use[] = { t }, ret_use[] = { i };
    CHECK(anvil_mir_set_current_block(fn, entry) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, i, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 10) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_branch(fn, cond) &&
          anvil_mir_set_current_block(fn, cond) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, c, cmp_uses, 2) &&
          anvil_mir_add_cond_branch(fn, c, body, done) && anvil_mir_set_current_block(fn, body) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, t, add_uses, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, i, copy_use, 1) &&
          anvil_mir_add_branch(fn, cond) && anvil_mir_set_current_block(fn, done) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_use, 1), "loop MachineIR should build");
    char error[192] = { 0 };
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "loop MachineIR should verify before rotation");
    CHECK(anvil_mir_duplicate_branch_targets(fn, 4) && anvil_mir_verify(fn, error, sizeof(error)), "rotation should keep valid MachineIR");
    CHECK(anvil_mir_coalesce_copies(fn) && anvil_mir_verify(fn, error, sizeof(error)), "coalescing should keep valid MachineIR");

    /* Blocks renumber as the test block, now reached only from the entry,
     * joins it: find the loop by its increment. */
    anvil_mir_block_t loop = ANVIL_MIR_NO_BLOCK;
    for (size_t k = 0; k < anvil_mir_num_instrs(fn); k++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, k, &info) && info.op == ANVIL_MIR_OP_ADD)
            loop = info.block;
    }
    size_t body_branches = 0, entry_tests = 0, copies = 0;
    bool add_writes_i = false;
    for (size_t k = 0; k < anvil_mir_num_instrs(fn); k++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(fn, k, &info))
            continue;
        if (info.block == loop && info.op == ANVIL_MIR_OP_BR_COND && info.true_block == loop && info.false_block != loop)
            body_branches++;
        if (info.block == entry && info.op == ANVIL_MIR_OP_BR_COND && info.true_block == loop)
            entry_tests++;
        copies += info.op == ANVIL_MIR_OP_COPY;
        add_writes_i |= info.op == ANVIL_MIR_OP_ADD && info.def == i;
    }
    (void)cond;
    (void)done;
    (void)body;
    CHECK(body_branches == 1, "the latch tests the condition and branches back by itself");
    CHECK(entry_tests == 1, "the loop entry tests the condition itself (the test block joined it)");
    CHECK(copies == 0 && add_writes_i, "the PHI copy disappears: the increment writes i directly");
    anvil_mir_func_destroy(fn);
}

static void test_linear_scan_respects_fixed_physical_registers(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_fixed");
    CHECK(fn != NULL, "MachineIR function should be created for fixed-reg test");
    if (!fn) return;

    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t normal = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t both[] = { fixed, normal };

    CHECK(anvil_mir_set_fixed_reg(fn, fixed, 0),
          "vreg should accept fixed physical register");

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, fixed, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, normal, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, both, 2);

    anvil_regalloc_class_config_t configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = NULL },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1),
          "class-aware linear scan should allocate fixed-register vregs");

    const anvil_regalloc_assignment_t *fixed_assignment =
        anvil_mir_get_assignment(fn, fixed);
    const anvil_regalloc_assignment_t *normal_assignment =
        anvil_mir_get_assignment(fn, normal);
    CHECK(fixed_assignment && !fixed_assignment->spilled &&
          fixed_assignment->phys_reg == 0,
          "fixed vreg should keep its requested physical register");
    CHECK(normal_assignment && !normal_assignment->spilled &&
          normal_assignment->phys_reg != 0,
          "overlapping normal vreg should avoid fixed physical register");

    anvil_mir_func_destroy(fn);
}

/* GPR register 0 and FPR register 0 are one storage (an alias); each
 * class has registers 0 and 1. */
static const anvil_regalloc_alias_t shared_zero[] = {{.reg = 0, .other_class = ANVIL_MIR_REG_FPR, .other_reg = 0}};

static bool allocate_aliased(anvil_mir_func_t *fn)
{
    anvil_regalloc_class_config_t configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .aliases = shared_zero, .num_aliases = 1},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 2},
    };
    char error[256] = "";
    bool ok = anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_regalloc_linear_scan_classes(fn, configs, 2) &&
              anvil_mir_verify(fn, error, sizeof(error));
    if (!ok && error[0])
        fprintf(stderr, "aliased allocation: %s\n", error);
    return ok;
}

static int assigned(const anvil_mir_func_t *fn, anvil_mir_vreg_t vreg)
{
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(fn, vreg);
    return assignment && !assignment->spilled ? assignment->phys_reg : -1;
}

/* Registers 0 and 1 hold 8-bit values, register 2 does not.  h and l,
 * 32-bit and live to the end, take 0 and 1; w, 32-bit and short, finds
 * only 2 free, and n, 8-bit, starts after w ends while h and l still hold
 * both narrow registers.  h gives its narrow register up to w and moves to
 * 2 (free over its whole interval), so that the narrow register comes free
 * when w ends and n takes it: nothing spills. */
static void test_narrow_register_for_a_later_narrow_value(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("narrow_later");
    anvil_mir_vreg_t h = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), l = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t w = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t short_uses[] = {w}, narrow_uses[] = {n}, long_uses[] = {h, l};
    bool built = anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, h, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, l, 2) &&
                 anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, w, 3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, short_uses, 1) &&
                 anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 4) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, narrow_uses, 1) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, long_uses, 2) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_regalloc_class_config_t configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .narrow_bits = 8, .narrow_regs = 0x3},
    };
    char error[256] = "";
    CHECK(built && anvil_regalloc_linear_scan_classes(fn, configs, 1) && anvil_mir_verify(fn, error, sizeof(error)),
          "the narrow-register function allocates");
    CHECK(assigned(fn, h) >= 0 && assigned(fn, l) >= 0 && assigned(fn, w) >= 0 && (assigned(fn, n) == 0 || assigned(fn, n) == 1),
          "a short wide value takes a narrow register a longer one gives up, and the later narrow value takes it: nothing spills");
    anvil_mir_func_destroy(fn);
}

/* The narrow-register search's steps (narrow_search_steps: holders looked
 * at, positions searched) allocating two long-lived 32-bit values in the
 * narrow registers of three and `count` short 32-bit values after them, no
 * 8-bit value to make room for: each short value asks whether one starts
 * before the long values end.  SIZE_MAX when it fails. */
static size_t narrow_swap_steps(size_t count)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("narrow_probe");
    anvil_mir_vreg_t h = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), l = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    bool built = anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, h, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, l, 2);
    for (size_t k = 0; built && k < count; k++) {
        anvil_mir_vreg_t w = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        built = anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, w, (int64_t)k) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &w, 1);
    }
    anvil_mir_vreg_t long_uses[] = {h, l};
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, long_uses, 2) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_regalloc_class_config_t configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .narrow_bits = 8, .narrow_regs = 0x3},
    };
    size_t steps = built && anvil_regalloc_linear_scan_classes(fn, configs, 1) ? fn->narrow_search_steps : SIZE_MAX;
    anvil_mir_func_destroy(fn);
    return steps;
}

/* The narrow-register search is linear: at most NARROW_STEPS_PER_VALUE
 * steps a value (the active holders and a binary search), where a scan up
 * to the long values' end took thousands. */
enum { NARROW_STEPS_PER_VALUE = 64 };

static void test_narrow_swap_scales(void)
{
    for (size_t count = 1000; count <= 40000; count *= 40) {
        size_t steps = narrow_swap_steps(count);
        CHECK(steps != SIZE_MAX, "the narrow-register probe allocates");
        CHECK(steps <= NARROW_STEPS_PER_VALUE * count, "the narrow-register search takes a bounded number of steps a value");
        if (steps > NARROW_STEPS_PER_VALUE * count)
            fprintf(stderr, "narrow probe: %zu values, %zu steps\n", count, steps);
    }
}

/* Registers of two classes sharing storage: values live together never
 * hold both, a clobber of one destroys a value in the other, a fixed
 * register displaces the holder of its alias into that holder's class, and
 * an alias given twice (or two aliases of one register) is checked. */
static void test_aliased_registers_share_storage(void)
{
    /* g takes GPR 0; f, live with it, cannot take FPR 0. */
    anvil_mir_func_t *fn = anvil_mir_func_create("alias_live");
    anvil_mir_vreg_t g = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_vreg_t both[] = {g, f};
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, g, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, both, 2);
    CHECK(allocate_aliased(fn), "aliased registers: allocation of two live values");
    CHECK(assigned(fn, g) == 0 && assigned(fn, f) == 1, "aliased registers: a value live with the alias's holder takes another register");
    anvil_mir_func_destroy(fn);

    /* Values apart in time share the storage. */
    fn = anvil_mir_func_create("alias_apart");
    g = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, g, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &g, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &f, 1);
    CHECK(allocate_aliased(fn), "aliased registers: allocation of values apart");
    CHECK(assigned(fn, g) == 0 && assigned(fn, f) == 0, "aliased registers: values apart share one storage");
    anvil_mir_func_destroy(fn);

    /* A clobber of GPR 0 while f lives keeps f out of FPR 0. */
    fn = anvil_mir_func_create("alias_clobber");
    f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &f, 1);
    CHECK(anvil_mir_set_instr_clobbers(fn, 1, ANVIL_MIR_REG_GPR, UINT64_C(1)), "aliased registers: a GPR clobber");
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &f, 1);
    CHECK(allocate_aliased(fn), "aliased registers: allocation across a clobber of the alias");
    CHECK(assigned(fn, f) == 1, "aliased registers: a clobber of the alias destroys the value");
    anvil_mir_func_destroy(fn);

    /* f holds FPR 0 when a value fixed in GPR 2, FPR 0's alias, starts: f
     * moves within its own pool, past FPR 5, whose alias GPR 1 holds h. */
    static const anvil_regalloc_alias_t two[] = {{.reg = 2, .other_class = ANVIL_MIR_REG_FPR, .other_reg = 0},
                                                 {.reg = 1, .other_class = ANVIL_MIR_REG_FPR, .other_reg = 5}};
    int gprs[] = {0, 1, 2}, fprs[] = {0, 5, 6};
    anvil_regalloc_class_config_t displacing[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = gprs, .aliases = two, .num_aliases = 2},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 3, .phys_regs = fprs},
    };
    fn = anvil_mir_func_create("alias_fixed");
    anvil_mir_vreg_t h = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    g = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    CHECK(anvil_mir_set_fixed_reg(fn, g, 2) && anvil_mir_set_fixed_reg(fn, h, 1), "aliased registers: fixed GPRs");
    anvil_mir_vreg_t three[] = {h, f, g};
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, h, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, g, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, three, 3);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    char displaced_error[256] = "";
    CHECK(anvil_regalloc_linear_scan_classes(fn, displacing, 2) && anvil_mir_verify(fn, displaced_error, sizeof(displaced_error)),
          "aliased registers: allocation around a fixed alias");
    CHECK(assigned(fn, g) == 2 && assigned(fn, h) == 1 && assigned(fn, f) == 6,
          "aliased registers: a fixed register moves the alias's holder within its class, past a register whose alias is held");
    anvil_mir_func_destroy(fn);

    /* The same alias from both classes is one alias; a second alias of one register is refused. */
    fn = anvil_mir_func_create("alias_twice");
    g = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, g, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &g, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    static const anvil_regalloc_alias_t back[] = {{.reg = 0, .other_class = ANVIL_MIR_REG_GPR, .other_reg = 0}};
    static const anvil_regalloc_alias_t other[] = {{.reg = 1, .other_class = ANVIL_MIR_REG_GPR, .other_reg = 0}};
    anvil_regalloc_class_config_t same[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .aliases = shared_zero, .num_aliases = 1},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 2, .aliases = back, .num_aliases = 1},
    };
    anvil_regalloc_class_config_t conflicting[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .aliases = shared_zero, .num_aliases = 1},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 2, .aliases = other, .num_aliases = 1},
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, same, 2), "aliased registers: one alias given from both classes");
    anvil_mir_reg_class_t other_class = ANVIL_MIR_REG_GPR;
    int other_reg = -1;
    CHECK(anvil_mir_get_register_alias(fn, ANVIL_MIR_REG_FPR, 0, &other_class, &other_reg) && other_class == ANVIL_MIR_REG_GPR && other_reg == 0 &&
              anvil_mir_registers_overlap(fn, ANVIL_MIR_REG_GPR, 0, ANVIL_MIR_REG_FPR, 0) && !anvil_mir_registers_overlap(fn, ANVIL_MIR_REG_GPR, 1, ANVIL_MIR_REG_FPR, 1),
          "aliased registers: the allocation answers which registers share storage");
    CHECK(!anvil_regalloc_linear_scan_classes(fn, conflicting, 2), "aliased registers: two aliases of one register are refused");
    CHECK(!anvil_mir_get_assignment(fn, g) && !anvil_mir_get_register_alias(fn, ANVIL_MIR_REG_FPR, 0, &other_class, &other_reg),
          "aliased registers: a refused allocation leaves no assignment and no alias behind");
    anvil_mir_func_destroy(fn);

    /* Printer scratch of GPR 0 while f lives keeps f out of FPR 0. */
    fn = anvil_mir_func_create("alias_scratch");
    f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &f, 1);
    CHECK(anvil_mir_set_instr_scratch(fn, 1, ANVIL_MIR_REG_GPR, UINT64_C(1)), "aliased registers: a GPR printer scratch");
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &f, 1);
    CHECK(allocate_aliased(fn), "aliased registers: allocation across printer scratch of the alias");
    CHECK(assigned(fn, f) == 1, "aliased registers: printer scratch of the alias destroys the value");
    anvil_mir_func_destroy(fn);
}

/* Spills and reloads beside a register's alias: a reload takes no
 * register with an alias (s reloads into GPR 1, beside f in FPR 0, the
 * alias of GPR 0, with the scratch register held), and a spill scratch
 * register with an alias is refused. */
static void test_aliased_registers_and_reloads(void)
{
    for (int refused = 0; refused < 2; refused++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("alias_reload");
        anvil_mir_vreg_t held = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), s = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t pair[] = {a, b}, last[] = {held, f};
        CHECK(anvil_mir_set_fixed_reg(fn, held, 8) && anvil_mir_set_live_in(fn, held, true) && anvil_mir_set_fixed_reg(fn, f, 0) &&
                  anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, s, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, a, 8) &&
                  anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, b, 16) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, pair, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, f, NULL, 0) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &s, 1) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, last, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
              "aliased reload MIR should be valid");
        int alloc_regs[] = {0, 1}, scratch_regs[] = {8}, aliased_scratch[] = {0}, fpr_regs[] = {0, 1};
        anvil_regalloc_class_config_t configs[] = {
            {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = alloc_regs, .aliases = shared_zero, .num_aliases = 1},
            {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 2, .phys_regs = fpr_regs},
        };
        anvil_regalloc_class_config_t scratch[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = refused ? aliased_scratch : scratch_regs}};
        bool allocated = anvil_regalloc_allocate(fn, configs, 2, scratch, 1);
        if (refused) {
            CHECK(!allocated, "aliased registers: a spill scratch register with an alias is refused");
            anvil_mir_func_destroy(fn);
            continue;
        }
        int reload = -1;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_SPILL_LOAD)
                reload = assigned(fn, info.def);
        }
        char error[256] = {0};
        CHECK(allocated && reload == 1 && anvil_mir_verify(fn, error, sizeof(error)), "aliased registers: s reloads into GPR 1, not the alias of f's register");
        if (error[0])
            fprintf(stderr, "aliased reload: %s\n", error);
        anvil_mir_func_destroy(fn);
    }
}

/* A loop's split register avoids the alias of a register the loop keeps
 * busy: v, spilled while four fixed values hold every GPR, may keep a
 * register in the loop, but not GPR 3, whose alias FPR 0 holds x
 * throughout (case 0), is clobbered by the loop's call (case 1), or keeps
 * only its low 32 bits across that call (case 2). */
static void test_aliased_registers_in_loop_splits(void)
{
    for (int busy = 0; busy < 3; busy++) {
        static const anvil_regalloc_alias_t third[] = {{.reg = 3, .other_class = ANVIL_MIR_REG_FPR, .other_reg = 0}};
        anvil_mir_func_t *fn = anvil_mir_func_create("alias_loop_split");
        anvil_mir_block_t entry = anvil_mir_current_block(fn), guard = anvil_mir_add_block(fn, "guard"), body = anvil_mir_add_block(fn, "body"),
                          done = anvil_mir_add_block(fn, "done");
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), held[4], n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t go = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
        bool built = anvil_mir_set_fixed_reg(fn, x, 0);
        for (int k = 0; k < 4; k++) {
            held[k] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
            built = built && anvil_mir_set_fixed_reg(fn, held[k], k) && anvil_mir_set_live_in(fn, held[k], true);
        }
        anvil_mir_vreg_t all[] = {held[0], held[1], held[2], held[3], v}, count[] = {n, one}, add[] = {sum, v}, last[] = {sum, v, x};
        built = built && anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, v, 0) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, all, 5) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, x, NULL, 0) &&
                anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 100) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, sum, 0) && anvil_mir_add_branch(fn, guard) &&
                anvil_mir_set_current_block(fn, guard) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, go, count, 2) && anvil_mir_add_cond_branch(fn, go, body, done) && anvil_mir_set_current_block(fn, body) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, count, 2);
        /* The loop's call clobbers FPR 0 (case 1) or FPR 1 (case 2). */
        if (busy)
            built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &n, 1) &&
                    anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_FPR, busy == 1 ? UINT64_C(1) : UINT64_C(2));
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, count, 2) && anvil_mir_add_cond_branch(fn, more, body, done) &&
                anvil_mir_set_current_block(fn, done) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, last, busy ? 2 : 3) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_registerless(fn, go, true) &&
                anvil_mir_set_registerless(fn, more, true);
        CHECK(built, "aliased loop-split MIR should be valid");
        int alloc_regs[] = {0, 1, 2, 3}, scratch_regs[] = {8, 9}, fpr_regs[] = {0, 1};
        anvil_regalloc_class_config_t configs[] = {
            {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4, .phys_regs = alloc_regs, .aliases = third, .num_aliases = 1},
            {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 2, .phys_regs = fpr_regs, .partially_preserved = busy == 2 ? UINT64_C(1) : 0, .preserved_bits = 32},
        };
        anvil_regalloc_class_config_t scratch[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = scratch_regs}};
        char error[256] = {0};
        CHECK(anvil_regalloc_allocate(fn, configs, 2, scratch, 1) && anvil_mir_verify(fn, error, sizeof(error)), "aliased loop-split MIR allocates and verifies");
        if (error[0])
            fprintf(stderr, "aliased loop split: %s\n", error);
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(fn, i, &info) && info.def != ANVIL_MIR_NO_VREG && anvil_mir_get_vreg_info(fn, info.def)->reg_class == ANVIL_MIR_REG_GPR &&
                info.block != entry)
                CHECK(assigned(fn, info.def) != 3, "aliased registers: nothing past the entry writes GPR 3 while its alias is busy");
        }
        anvil_mir_func_destroy(fn);
    }
}

static void test_linear_scan_moves_values_displaced_by_fixed_registers(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_fixed_displace");
    CHECK(fn != NULL, "MachineIR function should be created for displacement test");
    if (!fn) return;

    anvil_mir_vreg_t normal = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t both[] = { fixed, normal };
    CHECK(anvil_mir_set_fixed_reg(fn, fixed, 0), "vreg should accept fixed physical register");

    /* normal starts first and takes r0; the fixed interval then needs r0
     * while r1 is still free, so normal moves to r1 rather than spilling. */
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, normal, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, fixed, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, both, 2);

    anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = NULL } };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "linear scan should allocate displaced values");
    const anvil_regalloc_assignment_t *fixed_assignment = anvil_mir_get_assignment(fn, fixed);
    const anvil_regalloc_assignment_t *normal_assignment = anvil_mir_get_assignment(fn, normal);
    CHECK(fixed_assignment && !fixed_assignment->spilled && fixed_assignment->phys_reg == 0,
          "fixed vreg should keep its requested physical register");
    CHECK(normal_assignment && !normal_assignment->spilled && normal_assignment->phys_reg == 1,
          "a displaced value should move to a free register instead of spilling");
    CHECK(anvil_mir_num_spills(fn) == 0, "displacement with a free register should not spill");
    anvil_mir_func_destroy(fn);
}

static void test_linear_scan_uses_explicit_allocatable_register_list(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_allocatable_regs");
    CHECK(fn != NULL, "MachineIR function should be created for allocatable-reg test");
    if (!fn) return;

    anvil_mir_vreg_t v0 = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t uses[] = { v0 };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v0, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, uses, 1);

    int gpr_regs[] = { 9 };
    anvil_regalloc_class_config_t configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = gpr_regs },
    };

    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1),
          "linear scan should allocate from explicit register list");

    const anvil_regalloc_assignment_t *assignment =
        anvil_mir_get_assignment(fn, v0);
    CHECK(assignment && !assignment->spilled && assignment->phys_reg == 9,
          "allocation should use explicit physical register id");

    anvil_mir_func_destroy(fn);
}

/* A word marked narrow (anvil_mir_set_narrow) lives in the class's narrow
 * registers like a value of at most narrow_bits bits; an unmarked word may
 * take any register, the first of the list. */
static void test_linear_scan_keeps_narrow_values_in_narrow_registers(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_narrow_regs");
    CHECK(fn != NULL, "MachineIR function should be created for the narrow-register test");
    if (!fn) return;

    anvil_mir_vreg_t marked = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t plain = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t half = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 16);
    CHECK(anvil_mir_set_narrow(fn, marked, true), "a value can be marked narrow");
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, marked, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, plain, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, half, NULL, 0);
    anvil_mir_vreg_t uses[] = { marked, plain, half };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, uses, 3);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);

    /* Registers 8 and 9 are wide only; 0-3 also hold narrow values. */
    int gpr_regs[] = { 8, 9, 0, 1, 2, 3 };
    anvil_regalloc_class_config_t configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 6, .phys_regs = gpr_regs, .narrow_bits = 16, .narrow_regs = 0xf },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "linear scan should allocate the narrow-register function");

    const anvil_regalloc_assignment_t *a_marked = anvil_mir_get_assignment(fn, marked);
    const anvil_regalloc_assignment_t *a_plain = anvil_mir_get_assignment(fn, plain);
    const anvil_regalloc_assignment_t *a_half = anvil_mir_get_assignment(fn, half);
    CHECK(a_marked && !a_marked->spilled && a_marked->phys_reg >= 0 && a_marked->phys_reg <= 3, "a word marked narrow takes a narrow register");
    CHECK(a_half && !a_half->spilled && a_half->phys_reg >= 0 && a_half->phys_reg <= 3, "a 16-bit value takes a narrow register");
    CHECK(a_plain && !a_plain->spilled && a_plain->phys_reg == 8, "an unmarked word takes the first register of the list");
    CHECK(anvil_mir_get_vreg_info(fn, marked)->narrow && !anvil_mir_get_vreg_info(fn, plain)->narrow, "the mark is the value's alone");

    anvil_mir_func_destroy(fn);
}

/* With base registers (base_regs), a value a load or store takes as its
 * address prefers one of them, as does the pointer a constant step
 * advances into one (start of start + 4), and every other value a register
 * outside them, whatever the order of the list. */
static void test_linear_scan_prefers_base_registers_for_addresses(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_base_regs");
    CHECK(fn != NULL, "MachineIR function should be created for the base-register test");
    if (!fn) return;

    anvil_mir_vreg_t data = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t source = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t target = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t loaded = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t start = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t four = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t walked = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t again = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, data, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, source, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, target, NULL, 0);
    anvil_mir_vreg_t load_uses[] = { source };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, loaded, load_uses, 1);
    anvil_mir_vreg_t store_uses[] = { loaded, target };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, start, NULL, 0);
    anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, four, 4);
    anvil_mir_vreg_t step_uses[] = { start, four };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, walked, step_uses, 2);
    anvil_mir_vreg_t walk_uses[] = { walked };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, again, walk_uses, 1);
    anvil_mir_vreg_t uses[] = { data, again };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, uses, 2);

    /* Registers 8 to 10 hold bases; they come first in the list. */
    int gpr_regs[] = { 8, 9, 10, 0, 1, 2, 3 };
    anvil_regalloc_class_config_t configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 7, .phys_regs = gpr_regs, .base_regs = UINT64_C(7) << 8 },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "linear scan should allocate the base-register function");

    const anvil_regalloc_assignment_t *a_data = anvil_mir_get_assignment(fn, data);
    const anvil_regalloc_assignment_t *a_source = anvil_mir_get_assignment(fn, source);
    const anvil_regalloc_assignment_t *a_target = anvil_mir_get_assignment(fn, target);
    const anvil_regalloc_assignment_t *a_loaded = anvil_mir_get_assignment(fn, loaded);
    CHECK(a_source && !a_source->spilled && a_source->phys_reg >= 8 && a_source->phys_reg <= 10, "a load's address takes a base register");
    CHECK(a_target && !a_target->spilled && a_target->phys_reg >= 8 && a_target->phys_reg <= 10, "a store's address takes a base register");
    CHECK(a_data && !a_data->spilled && a_data->phys_reg >= 0 && a_data->phys_reg <= 3, "a value used as no address takes another register");
    CHECK(a_loaded && !a_loaded->spilled && a_loaded->phys_reg >= 0 && a_loaded->phys_reg <= 3, "a loaded value takes another register");
    const anvil_regalloc_assignment_t *a_start = anvil_mir_get_assignment(fn, start);
    CHECK(a_start && !a_start->spilled && a_start->phys_reg >= 8 && a_start->phys_reg <= 10, "a pointer a constant step advances takes a base register");

    anvil_mir_func_destroy(fn);
}

enum { SHAPE_VALUES = 64, SHAPE_NARROW_BITS = 16 };

/* A random function shape for the allocator: constants (rematerialized),
 * arithmetic, copies and truncations (views sharing their operand's
 * register), extensions, words marked narrow, diamonds whose arms merge
 * through copies (split ranges) and counted loops (values split around
 * them), under a pool and scratch registers like the m68k's: registers
 * 0 to 7 narrow, 9 wide, scratch 0, 1 and 9. */
typedef struct {
    anvil_mir_func_t *fn;
    unsigned long long state;
    anvil_mir_vreg_t values[SHAPE_VALUES];
    unsigned bits[SHAPE_VALUES];
    size_t count;
    bool ok;
} alloc_shape_t;

static unsigned shape_random(alloc_shape_t *shape, unsigned n)
{
    shape->state = shape->state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(shape->state >> 33) % n;
}

/* A value of `bits` (0: any width), its index in *index. */
static anvil_mir_vreg_t shape_pick(alloc_shape_t *shape, unsigned bits, size_t *index)
{
    size_t start = shape_random(shape, (unsigned)shape->count);
    for (size_t k = 0; k < shape->count; k++) {
        size_t i = (start + k) % shape->count;
        if (!bits || shape->bits[i] == bits) {
            if (index)
                *index = i;
            return shape->values[i];
        }
    }
    return ANVIL_MIR_NO_VREG;
}

static void shape_add(alloc_shape_t *shape, anvil_mir_vreg_t value, unsigned bits)
{
    size_t i = shape->count < SHAPE_VALUES ? shape->count++ : shape_random(shape, SHAPE_VALUES);
    shape->values[i] = value;
    shape->bits[i] = bits;
}

static anvil_mir_vreg_t shape_vreg(alloc_shape_t *shape, unsigned bits)
{
    return anvil_mir_add_vreg_ex(shape->fn, ANVIL_MIR_REG_GPR, (uint16_t)bits);
}

static void shape_instr(alloc_shape_t *shape)
{
    static const anvil_mir_opcode_t binary[] = {ANVIL_MIR_OP_ADD, ANVIL_MIR_OP_SUB, ANVIL_MIR_OP_XOR, ANVIL_MIR_OP_AND, ANVIL_MIR_OP_OR};
    unsigned kind = shape_random(shape, 10);
    size_t i = 0;
    anvil_mir_vreg_t a = shape_pick(shape, 0, &i), v = ANVIL_MIR_NO_VREG;
    unsigned bits = shape->bits[i];
    if (kind < 2) {
        bits = shape_random(shape, 4) ? 32 : SHAPE_NARROW_BITS;
        v = shape_vreg(shape, bits);
        shape->ok = shape->ok && anvil_mir_add_instr_imm(shape->fn, ANVIL_MIR_OP_MOV, v, (int64_t)shape_random(shape, 1000));
    } else if (kind < 5) {
        anvil_mir_vreg_t uses[] = {a, shape_pick(shape, bits, NULL)};
        v = shape_vreg(shape, bits);
        shape->ok = shape->ok && anvil_mir_add_instr(shape->fn, binary[shape_random(shape, 5)], v, uses, 2);
    } else if (kind < 6) {
        v = shape_vreg(shape, bits);
        shape->ok = shape->ok && anvil_mir_add_instr(shape->fn, ANVIL_MIR_OP_COPY, v, &a, 1);
    } else if (kind < 7 && bits == 32) {
        bits = shape_random(shape, 2) ? SHAPE_NARROW_BITS : 8;
        v = shape_vreg(shape, bits);
        shape->ok = shape->ok && anvil_mir_add_instr(shape->fn, ANVIL_MIR_OP_TRUNC, v, &a, 1);
    } else if (kind < 8 && bits < 32) {
        bits = 32;
        v = shape_vreg(shape, bits);
        shape->ok = shape->ok && anvil_mir_add_instr(shape->fn, shape_random(shape, 2) ? ANVIL_MIR_OP_ZEXT : ANVIL_MIR_OP_SEXT, v, &a, 1);
    } else {
        anvil_mir_vreg_t uses[] = {a, shape_pick(shape, 0, NULL)};
        shape->ok = shape->ok && anvil_mir_add_instr(shape->fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, uses, 1 + shape_random(shape, 2));
    }
    if (v == ANVIL_MIR_NO_VREG)
        return;
    if (bits == 32 && !shape_random(shape, 6))
        shape->ok = shape->ok && anvil_mir_set_narrow(shape->fn, v, true);
    shape_add(shape, v, bits);
}

static void shape_instrs(alloc_shape_t *shape, unsigned most)
{
    for (unsigned i = 0, count = shape_random(shape, most + 1); i < count; i++)
        shape_instr(shape);
}

/* An if-else whose arms each copy a value into one merged value. */
static void shape_diamond(alloc_shape_t *shape)
{
    anvil_mir_func_t *fn = shape->fn;
    anvil_mir_block_t here = anvil_mir_current_block(fn);
    anvil_mir_block_t then_block = anvil_mir_add_block(fn, "then"), else_block = anvil_mir_add_block(fn, "else"), join = anvil_mir_add_block(fn, "join");
    anvil_mir_vreg_t tested = shape_pick(shape, 32, NULL), merged = shape_vreg(shape, 32), condition = shape_vreg(shape, 8);
    anvil_mir_vreg_t compared[] = {tested, tested};
    shape->ok = shape->ok && anvil_mir_set_current_block(fn, here) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_EQ, condition, compared, 2) &&
                anvil_mir_add_cond_branch(fn, condition, then_block, else_block);
    size_t before = shape->count;
    anvil_mir_block_t arms[] = {then_block, else_block};
    for (size_t arm = 0; arm < 2; arm++) {
        shape->ok = shape->ok && anvil_mir_set_current_block(fn, arms[arm]);
        shape_instrs(shape, 6);
        anvil_mir_vreg_t source = shape_pick(shape, 32, NULL);
        shape->ok = shape->ok && anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, merged, &source, 1) && anvil_mir_add_branch(fn, join);
        shape->count = before;
    }
    shape->ok = shape->ok && anvil_mir_set_current_block(fn, join);
    shape_add(shape, merged, 32);
}

/* A counted loop reading values defined before it. */
static void shape_loop(alloc_shape_t *shape)
{
    anvil_mir_func_t *fn = shape->fn;
    anvil_mir_block_t here = anvil_mir_current_block(fn);
    anvil_mir_block_t body = anvil_mir_add_block(fn, "body"), done = anvil_mir_add_block(fn, "done");
    anvil_mir_vreg_t count = shape_vreg(shape, 32), one = shape_vreg(shape, 32), more = shape_vreg(shape, 8);
    shape->ok = shape->ok && anvil_mir_set_current_block(fn, here) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, count, 4) &&
                anvil_mir_add_branch(fn, body) && anvil_mir_set_current_block(fn, body);
    size_t before = shape->count;
    shape_instrs(shape, 8);
    anvil_mir_vreg_t step[] = {count, one}, test[] = {count, one};
    shape->ok = shape->ok && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, count, step, 2) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, test, 2) && anvil_mir_add_cond_branch(fn, more, body, done) &&
                anvil_mir_set_current_block(fn, done);
    shape->count = before;
}

/* 0: allocated and verified; 1: not built; 2: not allocated; 3: the
 * allocation does not verify; 4: a narrow value outside the narrow
 * registers. */
static int allocate_random_shape(unsigned long long seed, char *error, size_t error_len)
{
    alloc_shape_t shape = {.fn = anvil_mir_func_create("mir_random_shape"), .state = seed * 2654435761ULL + 1};
    shape.ok = shape.fn != NULL;
    for (int k = 0; shape.ok && k < 2; k++) {
        anvil_mir_vreg_t argument = shape_vreg(&shape, 32);
        shape.ok = anvil_mir_set_live_in(shape.fn, argument, true) && anvil_mir_set_fixed_reg(shape.fn, argument, 2 + k);
        shape_add(&shape, argument, 32);
    }
    for (unsigned part = 0, parts = 1 + shape_random(&shape, 4); shape.ok && part < parts; part++) {
        shape_instrs(&shape, 16);
        if (part + 1 < parts) {
            if (shape_random(&shape, 3))
                shape_diamond(&shape);
            else
                shape_loop(&shape);
        }
    }
    for (unsigned k = 0, tail = 1 + shape_random(&shape, 8); k < tail; k++) {
        anvil_mir_vreg_t uses[] = {shape_pick(&shape, 0, NULL), shape_pick(&shape, 0, NULL)};
        shape.ok = shape.ok && anvil_mir_add_instr(shape.fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, uses, 2);
    }
    shape.ok = shape.ok && anvil_mir_add_instr(shape.fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_verify(shape.fn, error, error_len);
    int registers[] = {0, 1, 9, 2, 3, 4}, scratch_registers[] = {0, 1, 9};
    const uint64_t narrow_registers = 0xff;
    anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4 + (int)shape_random(&shape, 3), .phys_regs = registers,
                                                .two_address = true, .narrow_bits = SHAPE_NARROW_BITS, .narrow_regs = narrow_registers}};
    anvil_regalloc_class_config_t scratch[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = scratch_registers,
                                                .narrow_bits = SHAPE_NARROW_BITS, .narrow_regs = narrow_registers}};
    int result = !shape.ok ? 1 : !anvil_regalloc_allocate(shape.fn, configs, 1, scratch, 1) ? 2 : !anvil_mir_verify(shape.fn, error, error_len) ? 3 : 0;
    for (size_t v = 0; result == 0 && v < anvil_mir_num_vregs(shape.fn); v++) {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(shape.fn, (anvil_mir_vreg_t)v);
        const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(shape.fn, (anvil_mir_vreg_t)v);
        bool narrow = info && !info->registerless && (info->narrow || info->size_bits <= SHAPE_NARROW_BITS);
        if (narrow && assignment && !assignment->spilled && assignment->phys_reg >= 0 && !(narrow_registers >> assignment->phys_reg & 1)) {
            snprintf(error, error_len, "vreg %zu, narrow, in register %d", v, assignment->phys_reg);
            result = 4;
        }
    }
    anvil_mir_func_destroy(shape.fn);
    return result;
}

/* Random shapes allocate into verified assignments with every narrow value
 * in a narrow register, through spills, rematerialized constants, split
 * ranges and scratch shortages: a value two of whose views share its
 * register at once (a copy and a truncation of it) stays there, since
 * spilled each view would be written from a reload into the register the
 * other still holds. */
static void test_random_shapes_allocate_narrow_values_and_views(void)
{
    enum { SHAPES = 20000 };
    int failed = 0;
    for (unsigned long long seed = 0; seed < SHAPES; seed++) {
        char error[256] = "";
        int result = allocate_random_shape(seed, error, sizeof(error));
        if (result && failed++ < 3)
            fprintf(stderr, "random shape %llu: result %d %s\n", seed, result, error);
    }
    CHECK(failed == 0, "random shapes allocate, verify and keep narrow values in narrow registers");
}

/* A registerless value under the numbered pool (no register list) names
 * register 0 and spills nothing. */
static void test_linear_scan_registerless_without_register_list(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_registerless");
    CHECK(fn != NULL, "MachineIR function should be created for registerless test");
    if (!fn) return;
    anvil_mir_vreg_t constant = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t value = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t add_uses[] = { value, constant };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, value, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, constant, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &sum, 1);
    CHECK(anvil_mir_set_registerless(fn, constant, true), "mark a value registerless");
    CHECK(anvil_regalloc_linear_scan(fn, 4), "linear scan allocates a registerless value without a register list");
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(fn, constant);
    CHECK(assignment && !assignment->spilled && assignment->phys_reg == 0, "a registerless value names the first register");
    anvil_mir_func_destroy(fn);
}

static void test_linear_scan_reuses_expired_registers_without_spills(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_reuse");
    CHECK(fn != NULL, "MachineIR function should be created for reuse test");
    if (!fn) return;

    anvil_mir_vreg_t v0 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t v1 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t v2 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t v3 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t add_uses[] = { v0, v1 };
    anvil_mir_vreg_t add2_uses[] = { v2, v1 };
    anvil_mir_vreg_t ret_uses[] = { v3 };

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v0, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v1, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v2, add_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v3, add2_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_uses, 1);

    CHECK(anvil_regalloc_linear_scan(fn, 3), "linear scan should allocate with 3 registers");
    CHECK(anvil_mir_num_spills(fn) == 0, "3 registers should avoid spills in reuse test");

    for (size_t i = 0; i < anvil_mir_num_vregs(fn); i++) {
        const anvil_regalloc_assignment_t *assignment =
            anvil_mir_get_assignment(fn, (anvil_mir_vreg_t)i);
        CHECK(assignment != NULL, "allocated vreg should have assignment");
        CHECK(!assignment->spilled, "reuse test vreg should not be spilled");
        CHECK(assignment->phys_reg >= 0 && assignment->phys_reg < 3,
              "physical register should be in requested range");
    }

    anvil_mir_func_destroy(fn);
}

static void test_linear_scan_marks_spills_when_pressure_exceeds_registers(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_spill");
    CHECK(fn != NULL, "MachineIR function should be created for spill test");
    if (!fn) return;

    anvil_mir_vreg_t v0 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t v1 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t v2 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t add_uses[] = { v0, v1 };
    anvil_mir_vreg_t ret_uses[] = { v2 };

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v0, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v1, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v2, add_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret_uses, 1);

    CHECK(anvil_regalloc_linear_scan(fn, 1), "linear scan should allocate with spills");
    CHECK(anvil_mir_num_spills(fn) > 0, "register pressure should force a spill");

    size_t valid_assignments = 0;
    for (size_t i = 0; i < anvil_mir_num_vregs(fn); i++) {
        const anvil_regalloc_assignment_t *assignment =
            anvil_mir_get_assignment(fn, (anvil_mir_vreg_t)i);
        if (!assignment) continue;
        if (assignment->spilled) {
            CHECK(assignment->spill_slot >= 0, "spilled vreg should have stack slot");
        } else {
            CHECK(assignment->phys_reg == 0, "single-register allocation should use r0");
        }
        valid_assignments++;
    }
    CHECK(valid_assignments == anvil_mir_num_vregs(fn),
          "each vreg should have an allocation result");

    anvil_mir_func_destroy(fn);
}

static void test_linear_scan_extends_loop_carried_values_to_backedge_exit(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_loop_liveness");
    CHECK(fn != NULL, "MachineIR function should be created for loop liveness test");
    if (!fn) return;

    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t header = anvil_mir_add_block(fn, "header");
    anvil_mir_block_t body = anvil_mir_add_block(fn, "body");
    CHECK(entry != ANVIL_MIR_NO_BLOCK &&
          header != ANVIL_MIR_NO_BLOCK &&
          body != ANVIL_MIR_NO_BLOCK,
          "loop liveness blocks should be created");

    anvil_mir_vreg_t carried = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t local = anvil_mir_add_vreg(fn);

    CHECK(anvil_mir_set_current_block(fn, entry),
          "entry should be selectable for loop liveness test");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, carried, NULL, 0),
          "entry should define initial loop-carried value");
    CHECK(anvil_mir_add_branch(fn, header),
          "entry should branch to loop header");

    anvil_mir_vreg_t carried_uses[] = { carried };
    CHECK(anvil_mir_set_current_block(fn, header),
          "header should be selectable for loop liveness test");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG,
                              carried_uses, 1),
          "header should consume loop-carried value");
    CHECK(anvil_mir_add_branch(fn, body),
          "header should branch to loop body");

    anvil_mir_vreg_t local_uses[] = { local };
    CHECK(anvil_mir_set_current_block(fn, body),
          "body should be selectable for loop liveness test");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, carried, NULL, 0),
          "body should update loop-carried value for the backedge");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, local, NULL, 0),
          "body should define a local value after the backedge update");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG,
                              local_uses, 1),
          "body should consume local value while carried value is live-out");
    CHECK(anvil_mir_add_branch(fn, header),
          "body should branch back to loop header");

    CHECK(anvil_regalloc_linear_scan(fn, 1),
          "linear scan should allocate loop liveness test");
    CHECK(anvil_mir_num_spills(fn) > 0,
          "loop-carried value should remain live to the backedge block exit");

    anvil_mir_func_destroy(fn);
}

/* A value live in a diamond's entry and right arm but dead in its left arm
 * (a lifetime hole in block order) leaves its register to the left arm's
 * values: two registers suffice where the interval alone needed three. */
static void test_linear_scan_shares_registers_in_lifetime_holes(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_holes");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t left = anvil_mir_add_block(fn, "left");
    anvil_mir_block_t right = anvil_mir_add_block(fn, "right");
    anvil_mir_block_t merge = anvil_mir_add_block(fn, "merge");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t held = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t first = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t second = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t held_use[] = {held}, pair[] = {first, second};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, held, 7) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1) && anvil_mir_add_cond_branch(fn, cond, left, right),
          "hole entry should be valid");
    /* left: the held value's last use, then two values live together. */
    CHECK(anvil_mir_set_current_block(fn, left) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, held_use, 1) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, first, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, second, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, pair, 2) && anvil_mir_add_branch(fn, merge),
          "hole left arm should be valid");
    CHECK(anvil_mir_set_current_block(fn, right) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, held_use, 1) && anvil_mir_add_branch(fn, merge),
          "hole right arm should be valid");
    CHECK(anvil_mir_set_current_block(fn, merge) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "hole merge should be valid");
    CHECK(anvil_regalloc_linear_scan(fn, 2), "linear scan should allocate the diamond with two registers");
    CHECK(anvil_mir_num_spills(fn) == 0, "the left arm's values take the held value's register in its hole");
    const anvil_regalloc_assignment_t *a = anvil_mir_get_assignment(fn, first), *b = anvil_mir_get_assignment(fn, second);
    CHECK(a && b && !a->spilled && !b->spilled && a->phys_reg != b->phys_reg, "values live together keep distinct registers");
    anvil_mir_func_destroy(fn);
}

/* A two-address class: a loop-carried value read, then defined again
 * mid-block (crc = (crc >> 8) ^ x) is free between the read and the
 * definition, so the shift takes its register; and a commutative result
 * whose first operand lives on takes its second operand's register. */
static void test_two_address_holes_and_commutative_hints(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_two_address");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t loop = anvil_mir_add_block(fn, "loop");
    anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_vreg_t crc = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t eight = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t shifted = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t shift_uses[] = {crc, eight}, xor_uses[] = {shifted, x}, sum_uses[] = {n, x}, keep[] = {n, sum}, step_uses[] = {n, one};
    anvil_mir_vreg_t test_uses[] = {n, one};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, crc, 0) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 10) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, eight, 8) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_branch(fn, loop),
          "two-address entry should be valid");
    CHECK(anvil_mir_set_current_block(fn, loop) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SHR, shifted, shift_uses, 2) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, x, 5) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_XOR, crc, xor_uses, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, sum_uses, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, step_uses, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, test_uses, 2) &&
              anvil_mir_add_cond_branch(fn, more, loop, exit),
          "two-address loop should be valid");
    CHECK(anvil_mir_set_current_block(fn, exit) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &crc, 1), "two-address exit should be valid");
    anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 8, .phys_regs = NULL, .two_address = true}};
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "linear scan should allocate the two-address loop");
    const anvil_regalloc_assignment_t *c = anvil_mir_get_assignment(fn, crc), *s = anvil_mir_get_assignment(fn, shifted);
    const anvil_regalloc_assignment_t *xs = anvil_mir_get_assignment(fn, x), *total = anvil_mir_get_assignment(fn, sum);
    CHECK(c && s && !c->spilled && !s->spilled && c->phys_reg == s->phys_reg, "the shift takes the loop-carried value's register in its hole");
    CHECK(xs && total && !xs->spilled && !total->spilled && xs->phys_reg == total->phys_reg,
          "a commutative result takes its second operand's register when the first lives on");
    anvil_mir_func_destroy(fn);
}

/* The registers of a class each instruction needs at once (values live
 * across it, its operands, its result), across a block boundary, the other
 * class not counted. */
static void test_class_pressure(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_pressure");
    anvil_mir_block_t entry = anvil_mir_current_block(fn), next = anvil_mir_add_block(fn, "next");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t f = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64), twice[] = {a, a};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 1) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, f, INT64_C(0x3ff0000000000000)) && anvil_mir_add_branch(fn, next) &&
              anvil_mir_set_current_block(fn, next) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, b, twice, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &f, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &b, 1),
          "the pressure MIR builds");
    static const size_t general[] = {1, 1, 1, 2, 1, 1}, floating[] = {0, 1, 1, 1, 1, 0};
    size_t *gprs = anvil_mir_class_pressure(fn, ANVIL_MIR_REG_GPR), *fprs = anvil_mir_class_pressure(fn, ANVIL_MIR_REG_FPR);
    bool counted = gprs && fprs && anvil_mir_num_instrs(fn) == sizeof(general) / sizeof(general[0]);
    for (size_t index = 0; counted && index < anvil_mir_num_instrs(fn); index++)
        counted = gprs[index] == general[index] && fprs[index] == floating[index];
    CHECK(counted, "class pressure counts the values live across, the operands and the result of each class");
    if (!counted && gprs && fprs) {
        for (size_t index = 0; index < anvil_mir_num_instrs(fn); index++)
            fprintf(stderr, "  instruction %zu: %zu general, %zu FP\n", index, gprs[index], fprs[index]);
    }
    free(gprs);
    free(fprs);
    anvil_mir_func_destroy(fn);
}

/* y > c ? y - c : y on a two-address class: both arms die at the select,
 * and its result takes the arm only the select reads (the difference),
 * whose register is free from the select on, before y, which the
 * subtraction read too.  Where selects only copy (no two-address class),
 * the second arm goes first. */
static void test_select_prefers_its_own_arm(void)
{
    for (int two_address = 0; two_address < 2; two_address++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_select_arm");
        anvil_mir_vreg_t y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64), c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t less = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64), chosen = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_FPR, 64);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t over = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t difference[] = {y, c}, compared[] = {a, b}, arms[] = {over, less, y};
        CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, y, INT64_C(0x4059000000000000)) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, c, INT64_C(0x4024000000000000)) &&
                  anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, b, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, less, difference, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, over, compared, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, chosen, arms, 3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &chosen, 1),
              "the select's MIR builds");
        anvil_regalloc_class_config_t configs[] = {
            {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 8, .phys_regs = NULL},
            {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 8, .phys_regs = NULL, .two_address = two_address, .select_copies = !two_address},
        };
        CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 2), "linear scan allocates the select");
        const anvil_regalloc_assignment_t *result = anvil_mir_get_assignment(fn, chosen), *own = anvil_mir_get_assignment(fn, less);
        const anvil_regalloc_assignment_t *shared = anvil_mir_get_assignment(fn, y);
        CHECK(result && own && shared && !result->spilled && !own->spilled && !shared->spilled &&
                  result->phys_reg == (two_address ? own : shared)->phys_reg,
              "a two-address select's result takes the arm only it reads, else the second arm");
        anvil_mir_func_destroy(fn);
    }
}

/* A back edge of the block order whose range holds a block entered from
 * outside it without passing its header (a cold path laid out late, joining
 * code that jumps back): no loop.  A constant in that block stays there
 * instead of moving to the header's outside predecessor, which does not
 * run before it. */
static void test_constants_stay_in_side_entered_ranges(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_side_entered_range");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t success = anvil_mir_add_block(fn, "success");
    anvil_mir_block_t epilogue = anvil_mir_add_block(fn, "epilogue");
    anvil_mir_block_t fallback = anvil_mir_add_block(fn, "fallback");
    anvil_mir_block_t joined = anvil_mir_add_block(fn, "joined");
    anvil_mir_vreg_t flag = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), zero = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t taken = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), constant = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t test[] = {flag, zero};
    CHECK(anvil_mir_set_live_in(fn, flag, true) && anvil_mir_set_fixed_reg(fn, flag, 0) && anvil_mir_set_current_block(fn, entry) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, zero, 0) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_EQ, taken, test, 2) &&
              anvil_mir_add_cond_branch(fn, taken, success, fallback) && anvil_mir_set_current_block(fn, success) &&
              anvil_mir_add_branch(fn, epilogue) && anvil_mir_set_current_block(fn, epilogue) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(fn, fallback) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, constant, 18) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &constant, 1) && anvil_mir_add_branch(fn, joined) &&
              anvil_mir_set_current_block(fn, joined) && anvil_mir_add_branch(fn, epilogue),
          "side-entered range builds");
    char error[256] = {0};
    bool verified = anvil_mir_hoist_materialized_constants(fn) && anvil_mir_verify(fn, error, sizeof(error));
    anvil_mir_block_t at = ANVIL_MIR_NO_BLOCK;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.def == constant)
            at = info.block;
    }
    CHECK(verified && at == fallback, "a constant in a block entered from the side of a back-edge range stays there");
    if (error[0])
        fprintf(stderr, "%s\n", error);
    anvil_mir_func_destroy(fn);
}

/* x + 1 in a loop whose cold path, laid out after the loop, redefines x
 * and jumps back into it: x is defined inside the loop, so the add stays
 * (computed before the loop it would miss the new x). */
static void test_invariants_see_cold_definitions(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_cold_redefinition");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t header = anvil_mir_add_block(fn, "header");
    anvil_mir_block_t latch = anvil_mir_add_block(fn, "latch");
    anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_block_t cold = anvil_mir_add_block(fn, "cold");
    anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t rare = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t bump[] = {x, one}, plus[] = {x, one}, step[] = {n, one};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, x, 5) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 10) &&
              anvil_mir_add_branch(fn, header) && anvil_mir_set_current_block(fn, header) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, y, plus, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &y, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_EQ, rare, step, 2) &&
              anvil_mir_add_cond_branch(fn, rare, cold, latch) && anvil_mir_set_current_block(fn, latch) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, step, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, step, 2) &&
              anvil_mir_add_cond_branch(fn, more, header, exit) && anvil_mir_set_current_block(fn, exit) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(fn, cold) &&
              anvil_mir_set_block_cold(fn, cold, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, x, bump, 2) && anvil_mir_add_branch(fn, latch),
          "cold redefinition builds");
    CHECK(anvil_mir_hoist_materialized_constants(fn), "hoisting materialized constants succeeds");
    anvil_mir_block_t at = ANVIL_MIR_NO_BLOCK;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.def == y)
            at = info.block;
    }
    CHECK(at == header, "an operation of a value a cold path in the loop redefines stays in the loop");
    anvil_mir_func_destroy(fn);
}

/* Natural loops and loop headers: entry 0 branches to 1 on both sides;
 * outer loop 1-3 (latch 3) around a self loop 2, both repeating 31 times
 * in 32 (so both headers, fallen into, are aligned), with a cold block 5
 * laid out after the exit 4, entered from 1 and jumping to 3; block 6 is
 * unreachable and jumps to 1. */
static void test_natural_loops(void)
{
    enum { REPEATS = ANVIL_PROB_ONE / 32 * 31 };
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_natural_loops");
    anvil_mir_block_t block[7];
    block[0] = anvil_mir_current_block(fn);
    for (int b = 1; b < 7; b++)
        block[b] = anvil_mir_add_block(fn, "b");
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    bool built = anvil_mir_set_live_in(fn, c, true) && anvil_mir_set_fixed_reg(fn, c, 0) && anvil_mir_set_current_block(fn, block[0]) &&
                 anvil_mir_add_cond_branch(fn, c, block[1], block[1]) && anvil_mir_set_current_block(fn, block[1]) &&
                 anvil_mir_add_cond_branch(fn, c, block[2], block[5]) && anvil_mir_set_current_block(fn, block[2]) &&
                 anvil_mir_add_cond_branch(fn, c, block[2], block[3]) && anvil_mir_set_branch_probability(fn, anvil_mir_num_instrs(fn) - 1, REPEATS) &&
                 anvil_mir_set_current_block(fn, block[3]) && anvil_mir_add_cond_branch(fn, c, block[1], block[4]) &&
                 anvil_mir_set_branch_probability(fn, anvil_mir_num_instrs(fn) - 1, REPEATS) && anvil_mir_set_current_block(fn, block[4]) &&
                 anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(fn, block[5]) &&
                 anvil_mir_set_block_cold(fn, block[5], true) && anvil_mir_add_branch(fn, block[3]) && anvil_mir_set_current_block(fn, block[6]) &&
                 anvil_mir_add_branch(fn, block[1]);
    CHECK(built, "natural-loop shape builds");
    static const bool outer_expected[7] = {false, true, true, true, false, true, false}, inner_expected[7] = {false, false, true, false, false, false, false};
    static const bool headers_expected[7] = {false, true, true, false, false, false, false};
    bool outer[7], inner[7], headers[7];
    anvil_mir_natural_loops_t *loops = built ? anvil_mir_natural_loops_create(fn) : NULL;
    size_t outer_loop = anvil_mir_natural_loop_of_header(loops, block[1]), inner_loop = anvil_mir_natural_loop_of_header(loops, block[2]);
    for (int b = 0; b < 7; b++) {
        outer[b] = anvil_mir_natural_loop_contains(loops, outer_loop, block[b]);
        inner[b] = anvil_mir_natural_loop_contains(loops, inner_loop, block[b]);
    }
    bool ok = loops && outer_loop != SIZE_MAX && inner_loop != SIZE_MAX && anvil_mir_natural_loop_innermost(loops, block[2]) == inner_loop &&
              anvil_mir_natural_loop_innermost(loops, block[5]) == outer_loop && anvil_mir_loop_header_blocks(fn, headers);
    anvil_mir_natural_loops_destroy(loops);
    CHECK(ok && !memcmp(outer, outer_expected, sizeof(outer)) && !memcmp(inner, inner_expected, sizeof(inner)) &&
              !memcmp(headers, headers_expected, sizeof(headers)),
          "natural loops hold their cold paths and nested loops, not unreachable or exit blocks");
    anvil_mir_func_destroy(fn);
}

/* An exit path laid out between a loop's header and its latch (block 2,
 * reached from block 5, which redefines x after the loop's header): it is
 * not in the loop, so x + 1 there stays where it is. */
static void test_exit_paths_inside_ranges_stay(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_exit_path_in_range");
    anvil_mir_block_t block[6];
    block[0] = anvil_mir_current_block(fn);
    for (int b = 1; b < 6; b++)
        block[b] = anvil_mir_add_block(fn, "b");
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t plus[] = {x, one};
    CHECK(anvil_mir_set_live_in(fn, c, true) && anvil_mir_set_fixed_reg(fn, c, 0) && anvil_mir_set_current_block(fn, block[0]) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, x, 5) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) &&
              anvil_mir_add_branch(fn, block[1]) && anvil_mir_set_current_block(fn, block[1]) &&
              anvil_mir_add_cond_branch(fn, c, block[3], block[5]) && anvil_mir_set_current_block(fn, block[2]) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, y, plus, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &y, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(fn, block[3]) &&
              anvil_mir_add_cond_branch(fn, c, block[1], block[4]) && anvil_mir_set_current_block(fn, block[4]) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) && anvil_mir_set_current_block(fn, block[5]) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, x, plus, 2) && anvil_mir_add_branch(fn, block[2]),
          "exit path inside a range builds");
    CHECK(anvil_mir_hoist_materialized_constants(fn), "hoisting materialized constants succeeds");
    anvil_mir_block_t at = ANVIL_MIR_NO_BLOCK;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.def == y)
            at = info.block;
    }
    CHECK(at == block[2], "an operation on an exit path laid out inside a loop's range stays there");
    anvil_mir_func_destroy(fn);
}

/* A symbol's address put in a register inside a loop goes to the loop's
 * entry, once for two uses of the same symbol. */
static void test_symbol_addresses_leave_loops(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_symbol_hoist");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t loop = anvil_mir_add_block(fn, "loop");
    anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_vreg_t n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t table = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), again = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), other = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t load_uses[] = {table}, again_uses[] = {again}, keep[] = {value, other}, step[] = {n, one};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 10) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_branch(fn, loop),
          "symbol hoist entry should be valid");
    CHECK(anvil_mir_set_current_block(fn, loop) && anvil_mir_add_instr_symbol(fn, ANVIL_MIR_OP_SYMBOL_ADDR, table, NULL, 0, "table") &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value, load_uses, 1) &&
              anvil_mir_add_instr_symbol(fn, ANVIL_MIR_OP_SYMBOL_ADDR, again, NULL, 0, "table") &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, other, again_uses, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, step, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, step, 2) && anvil_mir_add_cond_branch(fn, more, loop, exit),
          "symbol hoist loop should be valid");
    CHECK(anvil_mir_set_current_block(fn, exit) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0), "symbol hoist exit should be valid");
    CHECK(anvil_mir_hoist_materialized_constants(fn), "hoisting materialized constants succeeds");
    size_t in_loop = 0, outside = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_SYMBOL_ADDR) {
            in_loop += info.block == loop;
            outside += info.block == entry;
        }
    }
    CHECK(in_loop == 0 && outside == 1, "a symbol's address leaves the loop, once for both uses");
    anvil_mir_func_destroy(fn);
}

/* An invariant operation reading a constant that leaves the loop leaves
 * with it, after it (base + 1048576 computed once: the constant's MOV
 * and the add both reach the entry, in that order). */
static void test_invariant_of_hoisted_constant_leaves_loop(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_invariant_hoist");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t loop = anvil_mir_add_block(fn, "loop");
    anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
    anvil_mir_vreg_t n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t base = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), far = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t sum[] = {base, far}, load_uses[] = {address}, keep[] = {value}, step[] = {n, one};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 10) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr_symbol(fn, ANVIL_MIR_OP_SYMBOL_ADDR, base, NULL, 0, "data") &&
              anvil_mir_add_branch(fn, loop),
          "invariant hoist entry should be valid");
    CHECK(anvil_mir_set_current_block(fn, loop) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, far, 1048576) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, address, sum, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value, load_uses, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, step, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, step, 2) && anvil_mir_add_cond_branch(fn, more, loop, exit),
          "invariant hoist loop should be valid");
    CHECK(anvil_mir_set_current_block(fn, exit) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "invariant hoist exit should be valid");
    CHECK(anvil_mir_hoist_materialized_constants(fn), "hoisting materialized constants succeeds");
    size_t constant_at = SIZE_MAX, add_at = SIZE_MAX;
    anvil_mir_block_t constant_block = loop, add_block = loop;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(fn, i, &info))
            continue;
        if (info.op == ANVIL_MIR_OP_MOV && info.def == far) {
            constant_at = i;
            constant_block = info.block;
        } else if (info.op == ANVIL_MIR_OP_ADD && info.def == address) {
            add_at = i;
            add_block = info.block;
        }
    }
    CHECK(constant_block == entry && add_block == entry && constant_at < add_at, "the constant and the add of it leave the loop, in order");
    anvil_mir_func_destroy(fn);
}

/* Reloads a SELECT needs go before the compare it reads (spilled arms,
 * the condition in a register): the printers select on the compare's
 * flags, which nothing may separate from the select. */
static void test_select_reloads_precede_its_compare(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_select_bundle");
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), d = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), chosen = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t compared[] = {a, b}, arms[] = {cond, c, d};
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, c, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, d, 2) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 3) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, b, 4) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, cond, compared, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, chosen, arms, 3) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &chosen, 1),
          "select bundle MIR should be valid");
    int alloc_regs[] = {0, 1};
    anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = alloc_regs}};
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1), "select bundle should allocate with spills");
    const anvil_regalloc_assignment_t *arm = anvil_mir_get_assignment(fn, c), *flag = anvil_mir_get_assignment(fn, cond);
    CHECK(arm && arm->spilled && flag && !flag->spilled, "an arm spills, the condition keeps a register");
    int scratch_regs[] = {8, 9, 10};
    anvil_regalloc_class_config_t scratch_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = scratch_regs}};
    CHECK(anvil_mir_materialize_spills(fn, scratch_configs, 1), "select bundle spills materialize");
    bool adjacent = false;
    for (size_t i = 0; i + 1 < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info, next;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_CMP_LT && anvil_mir_get_instr_info(fn, i + 1, &next))
            adjacent = next.op == ANVIL_MIR_OP_SELECT;
    }
    CHECK(adjacent, "the select's reloads go before its compare");
    anvil_mir_func_destroy(fn);
}

/* A spilled first operand of an operation computed into it reloads into
 * the result's register: no copy before the two-address form. */
static void test_reload_into_result_register(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_reload_result");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
    anvil_mir_vreg_t keep[] = {a, b}, operands[] = {c, b}, last[] = {sum, c};
    /* c, live the longest, is the value spilled. */
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, b, 2) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, c, 3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, sum, operands, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, last, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "reload-into-result MIR should be valid");
    int alloc_regs[] = {0, 1};
    anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = alloc_regs, .two_address = true}};
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1), "reload-into-result should allocate with a spill");
    const anvil_regalloc_assignment_t *spilled = anvil_mir_get_assignment(fn, c), *result = anvil_mir_get_assignment(fn, sum);
    CHECK(spilled && spilled->spilled && result && !result->spilled, "the first operand spills, the difference keeps a register");
    int scratch_regs[] = {8, 9};
    anvil_regalloc_class_config_t scratch_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = scratch_regs}};
    CHECK(anvil_mir_materialize_spills(fn, scratch_configs, 1), "reload-into-result spills materialize");
    /* Materializing spills adds vregs and moves the assignment table. */
    result = anvil_mir_get_assignment(fn, sum);
    bool into_result = false;
    for (size_t i = 0; result && i + 1 < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info, next;
        /* A reload, or c's constant materialized again. */
        if (anvil_mir_get_instr_info(fn, i, &info) && (info.op == ANVIL_MIR_OP_SPILL_LOAD || info.op == ANVIL_MIR_OP_MOV) &&
            anvil_mir_get_instr_info(fn, i + 1, &next) && next.op == ANVIL_MIR_OP_SUB) {
            const anvil_regalloc_assignment_t *temp = anvil_mir_get_assignment(fn, info.def);
            into_result = temp && temp->phys_reg == result->phys_reg;
        }
    }
    CHECK(into_result, "the first operand reloads into the difference's register");
    anvil_mir_func_destroy(fn);
}

/* Spilled incoming stack arguments: where the target reads them from one
 * address anywhere (anvil_mir_func_set_incoming_args_reloadable), each use
 * reads the argument again and nothing is stored; elsewhere they get a
 * spill slot like any value. */
static void test_incoming_stack_arguments_reload(void)
{
    for (int reloadable = 0; reloadable < 2; reloadable++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_incoming_reload");
        anvil_mir_func_set_incoming_args_reloadable(fn, reloadable != 0);
        anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32), q = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t operands[] = {p, q}, keep[] = {sum, p, q};
        CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, p, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, q, 4) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, operands, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 3) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
              "incoming-argument MIR should be valid");
        int alloc_regs[] = {0};
        anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = alloc_regs}};
        int scratch_regs[] = {8, 9, 10};
        anvil_regalloc_class_config_t scratch_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = scratch_regs}};
        CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1) && anvil_mir_materialize_spills(fn, scratch_configs, 1),
              "incoming arguments allocate with spills");
        size_t stores = 0, reads = 0;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info))
                continue;
            stores += info.op == ANVIL_MIR_OP_SPILL_STORE;
            reads += info.op == ANVIL_MIR_OP_INCOMING_STACK_ARG;
        }
        if (reloadable)
            CHECK(stores == 0 && reads > 2, "a reloadable argument is read again at its uses, never stored");
        else
            CHECK(stores > 0 && reads == 2, "an argument read through a register a call replaces keeps a spill slot");
        anvil_mir_func_destroy(fn);
    }
}

/* Whether some instruction of `assembly` stores into the frame through
 * `frame` ("(%esp)"): a register spilled to a slot of its own. */
static bool stores_to_frame(const char *assembly, const char *frame)
{
    for (const char *line = assembly; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n'), *comma = strstr(line, ", ");
        const char *slot = comma ? strstr(comma, frame) : NULL;
        if (strncmp(line, "\tmov", 4) == 0 && slot && (!end || slot < end) && (!end || comma < end))
            return true;
    }
    return false;
}

/* i386 hex: h = h * 31 + (hi ^ (b >> 2)) over three stack arguments, with
 * two selects of `hi > 9` and `lo > 9`.  The arguments are read from their
 * slots, the compares only set the flags the cmovs read (no register), so
 * the counter, h, b, hi and lo stay in the seven registers: no spill store. */
static void test_hex_loop_keeps_its_values_in_registers(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
    anvil_cpu_model_t cpu;
    CHECK(anvil_cpu_model_lookup(ANVIL_ARCH_X86, "pentium4", &cpu) && anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK, "pentium4 is an i386 model");
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "hex");
    anvil_type_t *u8 = anvil_type_u8(ctx), *u32 = anvil_type_u32(ctx), *i32 = anvil_type_i32(ctx), *pbyte = anvil_type_ptr(ctx, u8);
    anvil_type_t *params[] = {pbyte, u32, pbyte};
    anvil_func_t *fn = anvil_func_create(module, "khex", anvil_type_func(ctx, u32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body"), *exit = anvil_block_create(fn, "exit");
    anvil_value_t *s = anvil_func_get_param(fn, 0), *n = anvil_func_get_param(fn, 1), *out = anvil_func_get_param(fn, 2);
    anvil_set_insert_point(ctx, fn->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, u32, "i"), *h = anvil_build_phi(ctx, u32, "h");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, i, n, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *b = anvil_build_zext(ctx, anvil_build_load(ctx, u8, anvil_build_gep(ctx, u8, s, &i, 1, "at"), "byte"), i32, "b");
    anvil_value_t *hi = anvil_build_sdiv(ctx, b, anvil_const_i32(ctx, 16), "hi"), *lo = anvil_build_smod(ctx, b, anvil_const_i32(ctx, 16), "lo");
    anvil_value_t *digits[] = {hi, lo};
    anvil_value_t *two_i = anvil_build_add(ctx, i, i, "two_i");
    for (int d = 0; d < 2; d++) {
        anvil_value_t *letter = anvil_build_cmp_gt(ctx, digits[d], anvil_const_i32(ctx, 9), "letter");
        anvil_value_t *base = anvil_build_select(ctx, letter, anvil_const_i32(ctx, 'a' - 10), anvil_const_i32(ctx, '0'), "base");
        anvil_value_t *index = d ? anvil_build_add(ctx, two_i, anvil_const_u32(ctx, 1), "odd") : two_i;
        anvil_build_store(ctx, anvil_build_trunc(ctx, anvil_build_add(ctx, digits[d], base, "char"), u8, "c"), anvil_build_gep(ctx, u8, out, &index, 1, "o"));
    }
    anvil_value_t *mix = anvil_build_bitcast(ctx, anvil_build_xor(ctx, hi, anvil_build_sar(ctx, b, anvil_const_i32(ctx, 2), "q"), "x"), u32, "mix");
    anvil_value_t *next_h = anvil_build_add(ctx, anvil_build_mul(ctx, h, anvil_const_u32(ctx, 31), "h31"), mix, "h1");
    anvil_value_t *next_i = anvil_build_add(ctx, i, anvil_const_u32(ctx, 1), "i1");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(i, anvil_const_u32(ctx, 0), fn->entry);
    anvil_phi_add_incoming(i, next_i, body);
    anvil_phi_add_incoming(h, anvil_const_u32(ctx, 0), fn->entry);
    anvil_phi_add_incoming(h, next_h, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, h);
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    CHECK(generated && !stores_to_frame(assembly, "(%esp)") && has_line(assembly, "\tcmov", NULL), "the i386 hex loop spills nothing");
    if (generated && stores_to_frame(assembly, "(%esp)"))
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* SystemZ reads arguments through the parameter list in R1, which a call
 * replaces: an argument read after a call comes from a register or a
 * spill slot, never again from the list (twelve arguments live across six
 * calls: more than the registers calls preserve). */
static void test_systemz_arguments_survive_calls(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ZARCH, NULL);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "zargs");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, i32};
    anvil_func_t *callee = anvil_func_declare(module, "touch", anvil_type_func(ctx, i32, params, 1, false));
    anvil_func_t *fn = anvil_func_create(module, "after_calls", anvil_type_func(ctx, i32, params, 12, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, fn->entry);
    anvil_value_t *total = anvil_const_i32(ctx, 0);
    for (int a = 0; a < 6; a++) {
        anvil_value_t *arg = anvil_func_get_param(fn, (size_t)a);
        anvil_value_t *result = NULL;
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), &arg, 1, "r", &result), "the call builds");
        total = anvil_build_add(ctx, total, anvil_build_add(ctx, result, arg, "s"), "t");
    }
    for (int a = 0; a < 12; a++)
        total = anvil_build_xor(ctx, total, anvil_func_get_param(fn, (size_t)a), "x");
    anvil_build_ret(ctx, total);
    char *assembly = NULL;
    size_t length = 0;
    bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    const char *call = generated ? strstr(assembly, "BALR  R14,R15") : NULL;
    /* The printer reads an argument as `L(G) R14,n(,R1)`. */
    CHECK(call && !strstr(call, "(,R1)\n"), "no SystemZ argument is read from the parameter list after a call");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* A block whose instructions enclose another block's (a copied test keeps
 * its block): v, defined in both and live out of each, keeps its register
 * in the enclosed block too, so w (defined there while v lives) takes
 * another one.  The allocation verifier checks every read. */
static void test_enclosed_block_keeps_live_out_ranges(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_enclosed_block");
    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t inner = anvil_mir_add_block(fn, "inner"), outer = anvil_mir_add_block(fn, "outer"), join = anvil_mir_add_block(fn, "join");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), zero = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t test = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t w = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t compared[] = {a, zero}, doubled[] = {a, a}, through[] = {v}, kept[] = {w}, summed[] = {a, zero}, result[] = {v, a, zero};
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 5) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, zero, 0) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, test, compared, 2) &&
              anvil_mir_add_cond_branch(fn, test, inner, outer) &&
              /* outer's first part, before inner's instructions */
              anvil_mir_set_current_block(fn, outer) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, compared, 2) &&
              anvil_mir_set_current_block(fn, inner) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v, doubled, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, w, through, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, kept, 1) &&
              anvil_mir_add_branch(fn, join) &&
              /* outer's second part, after them */
              anvil_mir_set_current_block(fn, outer) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v, summed, 2) && anvil_mir_add_branch(fn, join) &&
              anvil_mir_set_current_block(fn, join) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, result, 3) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "enclosed-block MIR should be valid");
    /* Three registers, a and zero live throughout: w needs v's unless v's
     * range in the enclosed block is kept. */
    int alloc_regs[] = {0, 1, 2};
    anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = alloc_regs}};
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1), "enclosed-block MIR allocates");
    const anvil_regalloc_assignment_t *value = anvil_mir_get_assignment(fn, v), *loaded = anvil_mir_get_assignment(fn, w);
    CHECK(value && loaded && (value->spilled || loaded->spilled || value->phys_reg != loaded->phys_reg),
          "a value live out of an enclosed block keeps its register there");
    char error[256] = {0};
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "the allocation verifier accepts it");
    if (error[0])
        fprintf(stderr, "%s\n", error);
    anvil_mir_func_destroy(fn);
}

static bool always_expensive(void *user, anvil_mir_reg_class_t reg_class, uint16_t size_bits, int64_t value)
{
    (void)user;
    (void)reg_class;
    (void)size_bits;
    (void)value;
    return true;
}

/* Under pressure a constant recomputable in one instruction gives up its
 * register first; one the target calls expensive competes by its weight,
 * so the rarely read argument spills instead (anvil_mir_func_set_recompute_costs). */
static void test_expensive_constants_compete_by_weight(void)
{
    for (int expensive = 0; expensive < 2; expensive++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_recompute_cost");
        if (expensive)
            anvil_mir_func_set_recompute_costs(fn, always_expensive, NULL, false);
        anvil_mir_vreg_t rare = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), constant = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t busy = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t hot[] = {constant, busy};
        bool built = anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, rare, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, constant, 123456789) &&
                     anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, busy, 8);
        for (int k = 0; k < 6; k++)
            built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, hot, 2);
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &rare, 1) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        CHECK(built, "recompute-cost MIR should be valid");
        int alloc_regs[] = {0, 1};
        anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = alloc_regs}};
        CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1), "recompute-cost MIR allocates");
        const anvil_regalloc_assignment_t *c = anvil_mir_get_assignment(fn, constant), *r = anvil_mir_get_assignment(fn, rare);
        if (expensive)
            CHECK(c && r && !c->spilled && r->spilled, "an expensive constant read often keeps its register; the rare argument spills");
        else
            CHECK(c && c->spilled, "a constant recomputed in one instruction gives up its register first");
        anvil_mir_func_destroy(fn);
    }
}

/* A reload takes any free register of the pool when the scratch registers
 * hold live values: s is reloaded where a and b are dead, beside the fixed
 * value in the only scratch register. */
static void test_reload_takes_a_free_pool_register(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_pool_reload");
    anvil_mir_vreg_t held = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), s = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t pair[] = {a, b};
    CHECK(anvil_mir_set_fixed_reg(fn, held, 8) && anvil_mir_set_live_in(fn, held, true) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, s, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, a, 8) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, b, 16) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, pair, 2) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &s, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, &held, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0),
          "pool-reload MIR should be valid");
    int alloc_regs[] = {0, 1}, scratch_regs[] = {8};
    anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = alloc_regs}};
    anvil_regalloc_class_config_t scratch_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = scratch_regs}};
    CHECK(anvil_regalloc_allocate(fn, alloc_configs, 1, scratch_configs, 1), "the reload fits a free pool register");
    bool pool = false;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_SPILL_LOAD) {
            const anvil_regalloc_assignment_t *temp = anvil_mir_get_assignment(fn, info.def);
            pool = temp && (temp->phys_reg == 0 || temp->phys_reg == 1);
        }
    }
    char error[256] = {0};
    CHECK(pool && anvil_mir_verify(fn, error, sizeof(error)), "s reloads into register 0 or 1; the verifier accepts it");
    anvil_mir_func_destroy(fn);
}

/* A compare the select after it reads is registerless; when the reloads
 * of both together exceed the scratch registers, allocation retries with
 * the two apart and the compare holds its boolean in a register again. */
static void test_unbundled_select_compare_gets_a_register(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_unbundled_select");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), d = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), chosen = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t compared[] = {a, b}, arms[] = {cond, c, d};
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, a, 0) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, b, 8) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, c, 16) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, d, 24) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, cond, compared, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SELECT, chosen, arms, 3) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, &chosen, 1) && anvil_mir_set_registerless(fn, cond, true),
          "unbundled-select MIR should be valid");
    int alloc_regs[] = {0}, scratch_regs[] = {8, 9};
    anvil_regalloc_class_config_t alloc_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = alloc_regs}};
    anvil_regalloc_class_config_t scratch_configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = scratch_regs}};
    CHECK(anvil_regalloc_allocate(fn, alloc_configs, 1, scratch_configs, 1), "the compare and the select allocate apart");
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(fn, cond);
    char error[256] = {0};
    CHECK(info && !info->registerless && anvil_mir_verify(fn, error, sizeof(error)), "the compare holds its boolean in a register again");
    anvil_mir_func_destroy(fn);
}

/* On every target with a select instruction, a compare whose only reader
 * is the select right after it takes no register: the dump lists its value
 * as registerless (x86 cmov, ARM64 csel, PowerPC isel, SystemZ LOCR). */
static void test_select_compares_are_registerless(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *cpu;
    } targets[] = {{ANVIL_ARCH_X86_64, NULL}, {ANVIL_ARCH_X86, "pentium4"}, {ANVIL_ARCH_ARM64, NULL},
                   {ANVIL_ARCH_PPC64LE, "power8"}, {ANVIL_ARCH_PPC32, "power8"}, {ANVIL_ARCH_ZARCH, "z196"}};
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
        anvil_cpu_model_t cpu;
        if (targets[t].cpu && anvil_cpu_model_lookup(targets[t].arch, targets[t].cpu, &cpu))
            anvil_ctx_set_cpu(ctx, cpu);
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        char *text = NULL;
        size_t text_size = 0;
        FILE *dump = open_memstream(&text, &text_size);
        anvil_ctx_set_mir_dump(ctx, dump);
        anvil_module_t *module = anvil_module_create(ctx, "select_compare");
        anvil_type_t *i32 = anvil_type_i32(ctx);
        anvil_type_t *params[] = {i32, i32, i32, i32};
        anvil_func_t *fn = anvil_func_create(module, "pick", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, fn->entry);
        anvil_value_t *less = anvil_build_cmp_lt(ctx, anvil_func_get_param(fn, 0), anvil_func_get_param(fn, 1), "less");
        anvil_build_ret(ctx, anvil_build_select(ctx, less, anvil_func_get_param(fn, 2), anvil_func_get_param(fn, 3), "picked"));
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        fclose(dump);
        /* The compare right before the select: "%N:rK = CMP_LT ..." then
         * "... = SELECT %N:rK, ...". */
        bool registerless = false;
        const char *select = text ? strstr(text, "= SELECT %") : NULL;
        if (generated && select) {
            unsigned value = 0;
            if (sscanf(select, "= SELECT %%%u", &value) == 1) {
                char needle[32];
                snprintf(needle, sizeof(needle), "  %%%u:", value);
                for (const char *at = strstr(text, needle); at && !registerless; at = strstr(at + 1, needle)) {
                    const char *end = strchr(at, '\n');
                    const char *mark = strstr(at, " registerless");
                    registerless = mark && (!end || mark < end) && at < strstr(text, "\nb0 ");
                }
            }
        }
        char message[96];
        snprintf(message, sizeof(message), "arch %d: the select's compare is registerless", (int)targets[t].arch);
        CHECK(generated && select && registerless, message);
        free(assembly);
        free(text);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

/* A value spilled while four fixed values hold every register keeps a
 * register in the loop after them, where one is free: read only (shape 0),
 * copied in on the entry edge; written too (shape 1), stored on the exit
 * edge.  Copies sit in landing blocks of the conditional edges, so the path
 * that skips the loop runs none.  A constant recomputed in one instruction
 * (shape 2) stays as it is. */
/* Whether every value from `first` on, the ones the allocation added
 * (loop-split copies, reload and spill temporaries), carries only its class
 * and register: not live in, not known extended, no fixed register beyond
 * the one it was given. */
static bool added_values_are_clean(const anvil_mir_func_t *fn, size_t first)
{
    for (size_t v = first; v < anvil_mir_num_vregs(fn); v++) {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(fn, (anvil_mir_vreg_t)v);
        if (!info || info->is_live_in || info->registerless || info->extended_bits != 0 || info->extended_signed ||
            (!info->has_fixed_reg && info->fixed_phys_reg != -1))
            return false;
    }
    return true;
}

static void test_spilled_values_keep_registers_in_loops(void)
{
#ifdef __GLIBC__
    /* Fresh and freed heap memory is filled, so a field the allocation
     * leaves unset in a value it adds is not zero by chance. */
    mallopt(M_PERTURB, 0xa5);
#endif
    for (int shape = 0; shape < 3; shape++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_loop_split");
        anvil_mir_block_t entry = anvil_mir_current_block(fn), guard = anvil_mir_add_block(fn, "guard"), body = anvil_mir_add_block(fn, "body"),
                          done = anvil_mir_add_block(fn, "done");
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), held[4], n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t go = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8), more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        bool built = true;
        for (int k = 0; k < 4; k++) {
            held[k] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
            built = built && anvil_mir_set_fixed_reg(fn, held[k], k) && anvil_mir_set_live_in(fn, held[k], true);
        }
        anvil_mir_vreg_t all[] = {held[0], held[1], held[2], held[3], v}, count[] = {n, one}, add[] = {sum, v}, bump[] = {v, one}, last[] = {sum, v};
        built = built && anvil_mir_set_current_block(fn, entry) &&
                (shape == 2 ? anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, v, 7) : anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, v, 0)) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, all, 5) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 100) &&
                anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, sum, 0) && anvil_mir_add_branch(fn, guard) && anvil_mir_set_current_block(fn, guard) &&
                anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_LT, go, count, 2) &&
                anvil_mir_add_cond_branch(fn, go, body, done) && anvil_mir_set_current_block(fn, body) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add, 2) && (shape != 1 || anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, v, bump, 2)) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, count, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, count, 2) &&
                anvil_mir_add_cond_branch(fn, more, body, done) && anvil_mir_set_current_block(fn, done) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, last, shape == 1 ? 2 : 1) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0) &&
                /* The compares only set flags, as a backend marks them. */
                anvil_mir_set_registerless(fn, go, true) && anvil_mir_set_registerless(fn, more, true);
        CHECK(built, "loop-split MIR should be valid");
        int alloc_regs[] = {0, 1, 2, 3}, scratch_regs[] = {8, 9};
        anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4, .phys_regs = alloc_regs}};
        anvil_regalloc_class_config_t scratch[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = scratch_regs}};
        char error[256] = {0};
        size_t values = anvil_mir_num_vregs(fn);
        CHECK(anvil_regalloc_allocate(fn, configs, 1, scratch, 1) && anvil_mir_verify(fn, error, sizeof(error)), "loop-split MIR allocates and verifies");
        CHECK(anvil_mir_num_vregs(fn) > values && added_values_are_clean(fn, values), "the values the allocation adds carry no stale facts");
        /* The loop: the block that branches to itself. */
        anvil_mir_block_t loop = ANVIL_MIR_NO_BLOCK;
        size_t in_loop = 0, recomputed = 0, stores_outside = 0, guard_spills = 0, landing = 0;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_BR_COND && info.true_block == info.block)
                loop = info.block;
        }
        for (size_t b = 0; b < anvil_mir_num_blocks(fn); b++) {
            anvil_mir_block_info_t block;
            if (anvil_mir_get_block_info(fn, b, &block) && block.name && strstr(block.name, ".split"))
                landing++;
        }
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info))
                continue;
            bool spill = info.op == ANVIL_MIR_OP_SPILL_LOAD || info.op == ANVIL_MIR_OP_SPILL_STORE;
            in_loop += info.block == loop && spill;
            recomputed += info.block == loop && info.op == ANVIL_MIR_OP_MOV && info.has_imm && info.imm == 7;
            stores_outside += info.block != loop && info.op == ANVIL_MIR_OP_SPILL_STORE && info.block != entry;
            anvil_mir_block_info_t block;
            guard_spills += spill && anvil_mir_get_block_info(fn, info.block, &block) && block.name && strcmp(block.name, "guard") == 0;
        }
        char message[96];
        snprintf(message, sizeof(message), "loop-split shape %d", shape);
        if (shape == 2)
            CHECK(loop != ANVIL_MIR_NO_BLOCK && recomputed == 1 && landing == 0, message);
        else
            CHECK(loop != ANVIL_MIR_NO_BLOCK && in_loop == 0 && guard_spills == 0 && landing == (size_t)(shape == 1 ? 2 : 1) &&
                      stores_outside == (size_t)(shape == 1), message);
        anvil_mir_func_destroy(fn);
    }
#ifdef __GLIBC__
    mallopt(M_PERTURB, 0);
#endif
}

/* Runs a function of moves, adds, subtracts, compares and branches with
 * its incoming stack argument `input`, over its values (`config` NULL) or
 * over the registers and spill slots the allocation with `config` gave
 * them, and returns the uses of the last KEEPALIVE before it returns: a
 * function allocated right computes what it did before.  An instruction
 * with clobbers (a call) overwrites them, and keeps only the preserved low
 * bits of the config's partially preserved registers. */
enum { RUN_REGISTERS_PER_CLASS = 64 /* the width of a class's register masks */, RUN_SLOTS = 16, RUN_STEPS = 100000, RUN_OUTPUTS = 4 };
#define RUN_CLOBBERED INT64_C(0x5a5a5a5a5a5a5a5a)

static bool run_location(const anvil_mir_func_t *fn, bool allocated, anvil_mir_vreg_t value, size_t *location)
{
    if (!allocated || anvil_mir_get_vreg_info(fn, value)->registerless) {
        *location = value;
        return true;
    }
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(fn, value);
    if (!assignment || assignment->spilled || assignment->phys_reg < 0 || assignment->phys_reg >= RUN_REGISTERS_PER_CLASS)
        return false;
    *location = anvil_mir_num_vregs(fn) + (size_t)assignment->reg_class * RUN_REGISTERS_PER_CLASS + (size_t)assignment->phys_reg;
    return true;
}

static bool run_mir(const anvil_mir_func_t *fn, const anvil_regalloc_class_config_t *config, int64_t input, int64_t *outputs, size_t *num_outputs)
{
    bool allocated = config != NULL;
    size_t instrs = anvil_mir_num_instrs(fn), locations = anvil_mir_num_vregs(fn) + ANVIL_MIR_REG_CLASS_COUNT * RUN_REGISTERS_PER_CLASS;
    int64_t *state = calloc(locations, sizeof(*state)), slots[RUN_SLOTS] = {0};
    anvil_mir_block_t block = 0;
    bool ok = state != NULL, done = false;
    for (size_t steps = 0; ok && !done && steps < RUN_STEPS; steps++) {
        anvil_mir_block_t next = ANVIL_MIR_NO_BLOCK;
        for (size_t i = 0; ok && !done && next == ANVIL_MIR_NO_BLOCK && i < instrs; i++) {
            anvil_mir_instr_info_t info;
            if (!anvil_mir_get_instr_info(fn, i, &info) || info.block != block)
                continue;
            int64_t in[RUN_OUTPUTS + 4] = {0};
            size_t def = 0;
            for (size_t u = 0; ok && u < info.num_uses && u < sizeof(in) / sizeof(in[0]); u++) {
                size_t location;
                ok = run_location(fn, allocated, anvil_mir_get_instr_use(fn, i, u), &location) || info.op == ANVIL_MIR_OP_KEEPALIVE;
                if (ok && info.op != ANVIL_MIR_OP_KEEPALIVE)
                    in[u] = state[location];
                else if (ok && run_location(fn, allocated, anvil_mir_get_instr_use(fn, i, u), &location))
                    in[u] = state[location];
            }
            if (ok && info.def != ANVIL_MIR_NO_VREG)
                ok = run_location(fn, allocated, info.def, &def);
            int slot = info.spill_slot;
            switch (ok ? info.op : ANVIL_MIR_OP_RET) {
            case ANVIL_MIR_OP_INCOMING_STACK_ARG:
                state[def] = input;
                break;
            case ANVIL_MIR_OP_MOV:
                state[def] = info.has_imm ? info.imm : in[0];
                break;
            case ANVIL_MIR_OP_COPY:
                state[def] = in[0];
                break;
            case ANVIL_MIR_OP_ADD:
                state[def] = in[0] + in[1];
                break;
            case ANVIL_MIR_OP_SUB:
                state[def] = in[0] - in[1];
                break;
            case ANVIL_MIR_OP_CMP_EQ:
                state[def] = in[0] == in[1];
                break;
            case ANVIL_MIR_OP_CMP_NE:
                state[def] = in[0] != in[1];
                break;
            case ANVIL_MIR_OP_CMP_LT:
                state[def] = in[0] < in[1];
                break;
            case ANVIL_MIR_OP_SPILL_LOAD:
                ok = slot >= 0 && slot < RUN_SLOTS;
                if (ok)
                    state[def] = slots[slot];
                break;
            case ANVIL_MIR_OP_SPILL_STORE:
                ok = slot >= 0 && slot < RUN_SLOTS;
                if (ok)
                    slots[slot] = in[0];
                break;
            case ANVIL_MIR_OP_CALL:
                break;
            case ANVIL_MIR_OP_KEEPALIVE:
                *num_outputs = info.num_uses < RUN_OUTPUTS ? info.num_uses : RUN_OUTPUTS;
                memcpy(outputs, in, *num_outputs * sizeof(*outputs));
                break;
            case ANVIL_MIR_OP_BR:
                next = info.true_block;
                break;
            case ANVIL_MIR_OP_BR_COND:
                next = in[0] ? info.true_block : info.false_block;
                break;
            case ANVIL_MIR_OP_RET:
                done = ok;
                break;
            default:
                ok = false;
                break;
            }
            for (size_t c = 0; ok && allocated && c < ANVIL_MIR_REG_CLASS_COUNT; c++) {
                if (!info.clobbers[c])
                    continue;
                size_t base = anvil_mir_num_vregs(fn) + c * RUN_REGISTERS_PER_CLASS;
                for (size_t r = 0; r < RUN_REGISTERS_PER_CLASS; r++) {
                    if (info.clobbers[c] >> r & 1)
                        state[base + r] = RUN_CLOBBERED;
                    else if (c == config->reg_class && (config->partially_preserved >> r & 1) && config->preserved_bits < 64)
                        state[base + r] &= (INT64_C(1) << config->preserved_bits) - 1;
                }
            }
        }
        ok = ok && (done || next != ANVIL_MIR_NO_BLOCK);
        block = next;
    }
    free(state);
    return ok && done;
}

/* Splits on irregular loop shapes, each run before and after allocation
 * (run_mir) with every value but a spilled incoming one (v) in the loops
 * held in a register; the six pool registers are taken at the entry, so v
 * spills, and free again in the loops:
 *  0: a written v leaves its loop through an unconditional branch (a store
 *     goes before it);
 *  1: a conditional entry whose two targets are the loop (both sides take
 *     the landing block);
 *  2: back edges 3 -> 1 and 5 -> 2, whose block ranges overlap: as natural
 *     loops the second (2-5) nests in the first (1-5), v read in both
 *     (the outer split borrows the inner one's register);
 *  3: loop 1 writes v and leaves straight into loop 2, which only reads it
 *     (the copy between their registers carries the newer v, which loop 2
 *     then stores on leaving);
 *  4: back edges 5 -> 1 and 8 -> 3: the natural loop 3-8 nests in 1-8, v
 *     written in 6 only, and the program leaves from 1 after passing
 *     8 -> 3 (the outer split, sharing the inner one's register, holds the
 *     newer v and stores it on leaving);
 *  5: no loop: an if/else (the pass leaves it as it is);
 *  6: an inner loop writing v nested in an outer one reading it (the
 *     outer split borrows the inner one's register);
 *  7: a loop with a call clobbering two registers, two others preserved
 *     only in their low 32 bits (v, 64 bits wide, stays out of all four);
 *  8: a loop whose cold path, laid out after the loop's exit, calls (the
 *     same clobbers) and jumps back into it: it is part of the loop, so v's
 *     register there survives the call. */
enum { SPLIT_SHAPES = 9, SPLIT_POOL = 6, SPLIT_CONDS = 4, SPLIT_CALL_SHAPE = 7, SPLIT_COLD_CALL_SHAPE = 8 };

static anvil_mir_func_t *build_split_shape(int shape)
{
    static const int blocks_of_shape[SPLIT_SHAPES] = {6, 5, 7, 4, 10, 4, 5, 3, 5};
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_loop_split_shapes");
    anvil_mir_block_t block[10];
    block[0] = anvil_mir_current_block(fn);
    for (int b = 1; b < blocks_of_shape[shape]; b++)
        block[b] = anvil_mir_add_block(fn, "b");
    anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), held[SPLIT_POOL], cond[SPLIT_CONDS];
    anvil_mir_vreg_t n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), m = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    bool built = true;
    for (int k = 0; k < SPLIT_POOL; k++) {
        held[k] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        built = built && anvil_mir_set_fixed_reg(fn, held[k], k) && anvil_mir_set_live_in(fn, held[k], true);
    }
    for (int k = 0; k < SPLIT_CONDS; k++) {
        cond[k] = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        built = built && anvil_mir_set_registerless(fn, cond[k], true);
    }
    anvil_mir_vreg_t all[SPLIT_POOL + 1], count[] = {n, one}, counts[] = {n, m}, ms[] = {m, one}, add[] = {sum, v}, bump[] = {v, one}, last[] = {sum, v};
    memcpy(all, held, sizeof(held));
    all[SPLIT_POOL] = v;
    built = built && anvil_mir_set_current_block(fn, block[0]) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_INCOMING_STACK_ARG, v, 0) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, all, SPLIT_POOL + 1) &&
            anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 100) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, m, 50) &&
            anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, sum, 0);
    int c = 0;
#define AT(b) anvil_mir_set_current_block(fn, block[b])
#define JUMP(b) anvil_mir_add_branch(fn, block[b])
#define TEST(op, operands, yes, no) (anvil_mir_add_instr(fn, op, cond[c], operands, 2) && anvil_mir_add_cond_branch(fn, cond[c++], block[yes], block[no]))
#define DO(op, def, operands) anvil_mir_add_instr(fn, ANVIL_MIR_OP_##op, def, operands, 2)
    switch (shape) {
    case 0: /* 1 guard, 2 body (writes v), 3 leaves by BR, 4 latch, 5 done. */
        built = built && JUMP(1) && AT(1) && TEST(ANVIL_MIR_OP_CMP_LT, count, 2, 5) && AT(2) && DO(ADD, v, bump) &&
                TEST(ANVIL_MIR_OP_CMP_EQ, count, 3, 4) && AT(3) && DO(ADD, sum, add) && JUMP(5) && AT(4) && DO(SUB, n, count) &&
                TEST(ANVIL_MIR_OP_CMP_NE, count, 2, 5) && AT(5);
        break;
    case 1: /* 1 enters 2 on both sides, 2-3 the loop, 4 done. */
        built = built && JUMP(1) && AT(1) && TEST(ANVIL_MIR_OP_CMP_LT, count, 2, 2) && AT(2) && DO(ADD, sum, add) && JUMP(3) && AT(3) &&
                DO(SUB, n, count) && TEST(ANVIL_MIR_OP_CMP_NE, count, 2, 4) && AT(4);
        break;
    case 2: /* Loops [1, 3] and [2, 5]. */
        built = built && JUMP(1) && AT(1) && DO(SUB, n, count) && JUMP(2) && AT(2) && DO(ADD, sum, add) && JUMP(3) && AT(3) &&
                DO(ADD, sum, add) && TEST(ANVIL_MIR_OP_CMP_NE, count, 1, 4) && AT(4) && DO(ADD, sum, add) && JUMP(5) && AT(5) &&
                DO(ADD, sum, add) && TEST(ANVIL_MIR_OP_CMP_LT, count, 2, 6) && AT(6);
        break;
    case 3: /* Loop 1 writes v, loop 2 reads it, 3 done. */
        built = built && JUMP(1) && AT(1) && DO(ADD, v, bump) && DO(SUB, n, count) && TEST(ANVIL_MIR_OP_CMP_NE, count, 1, 2) && AT(2) &&
                DO(ADD, sum, add) && DO(SUB, m, ms) && TEST(ANVIL_MIR_OP_CMP_NE, ms, 2, 3) && AT(3);
        break;
    case 4: /* Loops [1, 5] (exit at 1) and [3, 8]; 6 writes v. */
        built = built && JUMP(1) && AT(1) && DO(SUB, n, count) && TEST(ANVIL_MIR_OP_CMP_LT, count, 9, 2) && AT(2) && DO(ADD, sum, add) &&
                JUMP(3) && AT(3) && DO(ADD, sum, add) && JUMP(4) && AT(4) && DO(ADD, sum, add) && JUMP(5) && AT(5) &&
                TEST(ANVIL_MIR_OP_CMP_LT, counts, 6, 1) && AT(6) && DO(ADD, v, bump) && DO(SUB, m, ms) && JUMP(7) && AT(7) &&
                DO(ADD, sum, add) && JUMP(8) && AT(8) && JUMP(3) && AT(9);
        break;
    case 6: /* Outer [1, 3] around inner [2, 2], 4 done. */
        built = built && JUMP(1) && AT(1) && DO(ADD, sum, add) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, m, 3) && JUMP(2) && AT(2) &&
                DO(ADD, v, bump) && DO(ADD, sum, add) && DO(SUB, m, ms) && TEST(ANVIL_MIR_OP_CMP_NE, ms, 2, 3) && AT(3) && DO(SUB, n, count) &&
                TEST(ANVIL_MIR_OP_CMP_NE, count, 1, 4) && AT(4);
        break;
    case SPLIT_CALL_SHAPE: /* Loop 1 with the call, 2 done. */
        built = built && JUMP(1) && AT(1) && DO(ADD, sum, add) && anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
                anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, UINT64_C(0x3)) && DO(SUB, n, count) &&
                TEST(ANVIL_MIR_OP_CMP_NE, count, 1, 2) && AT(2);
        break;
    case SPLIT_COLD_CALL_SHAPE: /* 1 header, 2 latch, 3 exit, 4 cold. */
        built = built && JUMP(1) && AT(1) && DO(ADD, sum, add) && TEST(ANVIL_MIR_OP_CMP_EQ, count, 4, 2) && AT(2) && DO(SUB, n, count) &&
                TEST(ANVIL_MIR_OP_CMP_NE, count, 1, 3) && AT(4) && anvil_mir_set_block_cold(fn, block[4], true) &&
                anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
                anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, UINT64_C(0x3)) && JUMP(2) && AT(3);
        break;
    default: /* 1 or 2, then 3. */
        built = built && TEST(ANVIL_MIR_OP_CMP_LT, count, 1, 2) && AT(1) && DO(ADD, v, bump) && JUMP(3) && AT(2) && DO(ADD, sum, add) &&
                JUMP(3) && AT(3);
        break;
    }
#undef DO
#undef TEST
#undef JUMP
#undef AT
    built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, last, 2) &&
            anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    if (!built) {
        anvil_mir_func_destroy(fn);
        return NULL;
    }
    return fn;
}

static void test_loop_splits_on_irregular_shapes(void)
{
    /* Wider than the partially preserved registers keep. */
    const int64_t input = INT64_C(0x123456789);
    for (int shape = 0; shape < SPLIT_SHAPES; shape++) {
        anvil_mir_func_t *fn = build_split_shape(shape);
        char message[96];
        snprintf(message, sizeof(message), "irregular loop-split shape %d builds", shape);
        CHECK(fn != NULL, message);
        if (!fn)
            continue;
        int64_t expected[RUN_OUTPUTS] = {0}, actual[RUN_OUTPUTS] = {0};
        size_t num_expected = 0, num_actual = 0;
        bool reference = run_mir(fn, NULL, input, expected, &num_expected);
        anvil_mir_vreg_t first = (anvil_mir_vreg_t)anvil_mir_num_vregs(fn);
        int alloc_regs[SPLIT_POOL] = {0, 1, 2, 3, 4, 5}, scratch_regs[] = {8, 9};
        anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = SPLIT_POOL, .phys_regs = alloc_regs}};
        if (shape == SPLIT_CALL_SHAPE) {
            configs[0].partially_preserved = UINT64_C(0x30);
            configs[0].preserved_bits = 32;
        }
        anvil_regalloc_class_config_t scratch[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = scratch_regs}};
        char error[256] = {0};
        bool allocated = anvil_regalloc_allocate(fn, configs, 1, scratch, 1) && anvil_mir_verify(fn, error, sizeof(error));
        size_t landings = 0, stores_before_jump = 0, copies_between_splits = 0, copies_in_place = 0;
        for (size_t b = 0; b < anvil_mir_num_blocks(fn); b++) {
            anvil_mir_block_info_t info;
            landings += anvil_mir_get_block_info(fn, b, &info) && info.name && strstr(info.name, ".split");
        }
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info, before;
            if (!anvil_mir_get_instr_info(fn, i, &info))
                continue;
            if (info.op == ANVIL_MIR_OP_BR && i > 0 && anvil_mir_get_instr_info(fn, i - 1, &before) && before.op == ANVIL_MIR_OP_SPILL_STORE &&
                before.block == info.block)
                stores_before_jump++;
            if (info.op == ANVIL_MIR_OP_COPY && info.def >= first && anvil_mir_get_instr_use(fn, i, 0) >= first) {
                bool same = anvil_mir_get_assignment(fn, info.def)->phys_reg == anvil_mir_get_assignment(fn, anvil_mir_get_instr_use(fn, i, 0))->phys_reg;
                copies_in_place += same;
                copies_between_splits += !same;
            }
        }
        bool ran = allocated && run_mir(fn, configs, input, actual, &num_actual);
        bool shaped = shape == 5 ? landings == 0 : landings > 0 || shape == 0 || shape == SPLIT_CALL_SHAPE || shape == SPLIT_COLD_CALL_SHAPE;
        shaped = shaped && (shape != 0 || stores_before_jump > 0) && (shape != 3 || copies_between_splits > 0) &&
                 ((shape != 2 && shape != 4 && shape != 6) || copies_in_place > 0);
        snprintf(message, sizeof(message), "irregular loop-split shape %d computes what it did before allocation", shape);
        CHECK(reference && ran && num_actual == num_expected && !memcmp(actual, expected, sizeof(expected)) && shaped, message);
        if (error[0])
            fprintf(stderr, "%s\n", error);
        anvil_mir_func_destroy(fn);
    }
}

static void test_split_keeps_return_bundles_contiguous(void)
{
    char error[192] = { 0 };
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_split_ret_bundle");
    CHECK(fn != NULL, "MachineIR function should be created for split bundle test");
    if (!fn) return;

    anvil_mir_vreg_t x = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t a = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t b = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t x_uses[] = { x, x };
    anvil_mir_vreg_t xa_uses[] = { x, a };
    anvil_mir_vreg_t a_use[] = { a };
    anvil_mir_vreg_t b_use[] = { b };

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, x, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, a, x_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, b, xa_uses, 2);
    anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "clobbering", ANVIL_CC_CDECL, false, 0);
    CHECK(anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, 1),
          "the call should clobber the only register");
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET_VALUE_PART, ANVIL_MIR_NO_VREG, a_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET_VALUE_PART, ANVIL_MIR_NO_VREG, b_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);

    CHECK(anvil_regalloc_linear_scan(fn, 1), "split allocation should succeed");
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info, after;
        if (!anvil_mir_get_instr_info(fn, i, &info) || info.op != ANVIL_MIR_OP_RET_VALUE_PART)
            continue;
        anvil_mir_opcode_t next = anvil_mir_get_instr_info(fn, i + 1, &after) ? after.op : ANVIL_MIR_OP_INVALID;
        CHECK(next == ANVIL_MIR_OP_RET_VALUE_PART || next == ANVIL_MIR_OP_RET,
              "split reloads must not separate a return bundle");
    }
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "split return bundle should still verify");
    anvil_mir_func_destroy(fn);
}

/* A value redefined after a call on one path is not live across that call:
 * it keeps a register the call clobbers instead of spilling. */
static void test_linear_scan_keeps_registers_across_clobbers_in_holes(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_clobber_hole");
    CHECK(fn != NULL, "MachineIR function should be created for hole test");
    if (!fn) return;

    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t rare = anvil_mir_add_block(fn, "rare");
    anvil_mir_block_t merge = anvil_mir_add_block(fn, "merge");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t value_use[] = { value };
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 1) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1) && anvil_mir_add_cond_branch(fn, cond, rare, merge),
          "hole entry should be valid");
    CHECK(anvil_mir_set_current_block(fn, rare) &&
          anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "clobbering", ANVIL_CC_CDECL, false, 0) &&
          anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, 3) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 2) && anvil_mir_add_branch(fn, merge),
          "hole path should redefine the value after its call");
    CHECK(anvil_mir_set_current_block(fn, merge) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, value_use, 1),
          "hole merge should use the value");

    anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = NULL } };
    const anvil_regalloc_assignment_t *assignment = NULL;
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "hole allocation should succeed");
    assignment = anvil_mir_get_assignment(fn, value);
    CHECK(assignment && !assignment->spilled && anvil_mir_num_spills(fn) == 0,
          "a value not live across a clobber should keep its register");

    /* Live across the call (used after it, not redefined): spilled. */
    anvil_mir_func_t *live = anvil_mir_func_create("mir_clobber_live");
    anvil_mir_vreg_t kept = anvil_mir_add_vreg_ex(live, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t kept_use[] = { kept };
    CHECK(live && anvil_mir_add_instr_imm(live, ANVIL_MIR_OP_MOV, kept, 1) &&
          anvil_mir_add_call(live, ANVIL_MIR_NO_VREG, NULL, 0, "clobbering", ANVIL_CC_CDECL, false, 0) &&
          anvil_mir_set_instr_clobbers(live, anvil_mir_num_instrs(live) - 1, ANVIL_MIR_REG_GPR, 3) &&
          anvil_mir_add_instr(live, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, kept_use, 1) &&
          anvil_regalloc_linear_scan_classes(live, configs, 1),
          "live-across allocation should succeed");
    CHECK(anvil_mir_num_spills(live) == 1, "a value live across a clobber must not keep a clobbered register");

    anvil_mir_func_destroy(live);
    anvil_mir_func_destroy(fn);
}

/* Printer scratch at an instruction excludes its operands, its result and
 * the values live across it from those registers, and nothing elsewhere. */
static void test_linear_scan_keeps_operands_out_of_printer_scratch(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_printer_scratch");
    CHECK(fn != NULL, "MachineIR function should be created for scratch test");
    if (!fn) return;

    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t across = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t quotient = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t after = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t divide[] = { a, b }, add[] = { quotient, across }, ret[] = { sum }, later[] = { sum, sum };
    CHECK(anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 7) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, b, 3) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, across, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SDIV, quotient, divide, 2) &&
          anvil_mir_set_instr_scratch(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, 3) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, after, later, 2) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, ret, 1),
          "scratch function should build");

    anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 6, .phys_regs = NULL } };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1) && anvil_mir_num_spills(fn) == 0, "scratch allocation should succeed without spills");
    anvil_mir_vreg_t excluded[] = { a, b, across, quotient };
    for (size_t i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++) {
        const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(fn, excluded[i]);
        CHECK(assignment && assignment->phys_reg > 1, "operands, result and live-across values avoid the instruction's scratch");
    }
    const anvil_regalloc_assignment_t *free_after = anvil_mir_get_assignment(fn, after);
    CHECK(free_after && free_after->phys_reg <= 1, "a value away from the instruction takes its scratch registers");
    char error[160] = { 0 };
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "scratch allocation should verify");
    anvil_mir_func_destroy(fn);
}

/* A value live across a call in a cold block is saved and restored there:
 * only the copy crosses the call, and the value keeps a register the call
 * clobbers instead of being spilled for the whole function. */
static void test_cold_calls_split_values_around_them(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_cold_split");
    CHECK(fn != NULL, "MachineIR function should be created for cold split test");
    if (!fn) return;

    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t rare = anvil_mir_add_block(fn, "rare");
    anvil_mir_block_t merge = anvil_mir_add_block(fn, "merge");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t value_use[] = { value };
    CHECK(anvil_mir_set_block_cold(fn, rare, true), "rare block should be marked cold");
    CHECK(anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 1) &&
          anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1) && anvil_mir_add_cond_branch(fn, cond, rare, merge),
          "cold split entry should be valid");
    CHECK(anvil_mir_set_current_block(fn, rare) &&
          anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "clobbering", ANVIL_CC_CDECL, false, 0) &&
          anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, 3) && anvil_mir_add_branch(fn, merge),
          "cold block should call a clobbering routine");
    CHECK(anvil_mir_set_current_block(fn, merge) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, value_use, 1),
          "merge should use the value after the call");

    anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 2, .phys_regs = NULL } };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "cold split allocation should succeed");
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(fn, value);
    CHECK(assignment && !assignment->spilled, "a value live across a cold call should keep its register");
    size_t copies = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_COPY && info.block == rare)
            copies++;
    }
    CHECK(copies == 2, "the cold block should save and restore the value around its call");
    char error[192] = { 0 };
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "cold split function should still verify");
    anvil_mir_func_destroy(fn);
}

/* Registers 2 and 3 survive the cold call only in their low 32 bits: a
 * 32-bit value stays in one of them across it with no copy, a 64-bit one is
 * saved and restored around the call in a register the call clobbers. */
static void cold_call_partial_case(uint16_t value_bits, bool split)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_cold_partial");
    CHECK(fn != NULL, "MachineIR function should be created for the partial cold split test");
    if (!fn) return;

    anvil_mir_block_t entry = anvil_mir_current_block(fn);
    anvil_mir_block_t rare = anvil_mir_add_block(fn, "rare");
    anvil_mir_block_t merge = anvil_mir_add_block(fn, "merge");
    anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
    anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, value_bits);
    anvil_mir_vreg_t value_use[] = { value };
    CHECK(anvil_mir_set_block_cold(fn, rare, true) && anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 1) &&
              anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, cond, 1) && anvil_mir_add_cond_branch(fn, cond, rare, merge) &&
              anvil_mir_set_current_block(fn, rare) && anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "clobbering", ANVIL_CC_CDECL, false, 0) &&
              anvil_mir_set_instr_clobbers(fn, anvil_mir_num_instrs(fn) - 1, ANVIL_MIR_REG_GPR, 3) && anvil_mir_add_branch(fn, merge) &&
              anvil_mir_set_current_block(fn, merge) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, value_use, 1),
          "the partial cold split function builds");

    anvil_regalloc_class_config_t configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4, .phys_regs = NULL, .partially_preserved = UINT64_C(0xc), .preserved_bits = 32 },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, configs, 1), "partial cold split allocation should succeed");
    const anvil_regalloc_assignment_t *assignment = anvil_mir_get_assignment(fn, value);
    CHECK(assignment && !assignment->spilled, "a value live across a cold call keeps a register");
    size_t copies = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_COPY && info.block == rare)
            copies++;
    }
    if (split)
        CHECK(copies == 2, "a value wider than the preserved bits is saved and restored around the cold call");
    else
        CHECK(copies == 0 && assignment && assignment->phys_reg >= 2, "a value the preserved bits hold stays in a preserved register");
    char error[192] = { 0 };
    CHECK(anvil_mir_verify(fn, error, sizeof(error)), "partial cold split function should still verify");
    anvil_mir_func_destroy(fn);
}

static void test_cold_calls_keep_partially_preserved_values(void)
{
    cold_call_partial_case(32, false);
    cold_call_partial_case(64, true);
}

static void test_machine_ir_invalidates_allocations_after_new_vreg(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_invalidate");
    CHECK(fn != NULL, "MachineIR function should be created for invalidation test");
    if (!fn) return;

    anvil_mir_vreg_t v0 = anvil_mir_add_vreg(fn);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, v0, NULL, 0);

    CHECK(anvil_regalloc_linear_scan(fn, 1),
          "linear scan should allocate before invalidation");
    CHECK(anvil_mir_get_assignment(fn, v0) != NULL,
          "allocation result should exist before mutation");

    anvil_mir_vreg_t v1 = anvil_mir_add_vreg(fn);
    CHECK(v1 == 1, "new vreg should be added after allocation");
    CHECK(anvil_mir_get_assignment(fn, v0) == NULL,
          "adding a vreg should invalidate stale allocation results");

    anvil_mir_func_destroy(fn);
}

static bool assignment_uses_phys(const anvil_regalloc_assignment_t *assignment,
                                 const int *phys_regs,
                                 size_t num_phys_regs)
{
    if (!assignment || assignment->spilled) return false;

    for (size_t i = 0; i < num_phys_regs; i++) {
        if (assignment->phys_reg == phys_regs[i]) return true;
    }
    return false;
}

static void test_materialize_spills_inserts_loads_stores_and_scratch_temps(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_spill_materialize");
    CHECK(fn != NULL, "MachineIR function should be created for spill materialization");
    if (!fn) return;

    anvil_mir_vreg_t live = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t s0 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t s1 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t all_uses[] = { live, s0, s1 };
    anvil_mir_vreg_t add_uses[] = { s0, s1 };
    anvil_mir_vreg_t ret_uses[] = { sum };

    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, live, NULL, 0),
          "spill materialization should define live value");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, s0, NULL, 0),
          "spill materialization should define first spill candidate");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, s1, NULL, 0),
          "spill materialization should define second spill candidate");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add_uses, 2),
          "spill materialization should use two spill candidates together");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG,
                              all_uses, 3),
          "spill materialization should keep all values live");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG,
                              ret_uses, 1),
          "spill materialization should return sum");

    int alloc_regs[] = { 0 };
    anvil_regalloc_class_config_t alloc_configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = alloc_regs },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1),
          "spill materialization test should allocate with spills");
    CHECK(anvil_mir_num_spills(fn) >= 2,
          "spill materialization test should force at least two spill slots");

    size_t original_instrs = anvil_mir_num_instrs(fn);
    bool spilled_before[4] = { false, false, false, false };
    for (anvil_mir_vreg_t v = 0; v < 4; v++) {
        const anvil_regalloc_assignment_t *assignment =
            anvil_mir_get_assignment(fn, v);
        spilled_before[v] = assignment && assignment->spilled;
    }

    int scratch_regs[] = { 8, 9, 10 };
    anvil_regalloc_class_config_t scratch_configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = scratch_regs },
    };
    CHECK(anvil_mir_materialize_spills(fn, scratch_configs, 1),
          "spill materialization should insert spill loads and stores");
    CHECK(anvil_mir_num_instrs(fn) > original_instrs,
          "spill materialization should expand the instruction stream");
    /* Read under valgrind (make test-valgrind): the temporaries' records were left partly uninitialized. */
    for (anvil_mir_vreg_t v = 4; v < anvil_mir_num_vregs(fn); v++) {
        const anvil_mir_vreg_info_t *temp = anvil_mir_get_vreg_info(fn, v);
        CHECK(temp && temp->extended_bits == 0 && !temp->extended_signed && !temp->is_live_in && !temp->registerless,
              "a spill temporary carries no ABI extension, live-in or registerless mark");
    }

    size_t spill_loads = 0;
    size_t spill_stores = 0;
    bool saw_two_adjacent_spill_loads = false;
    bool saw_store_for_spilled_def = false;

    for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
        anvil_mir_instr_info_t info;
        CHECK(anvil_mir_get_instr_info(fn, i, &info),
              "materialized spill instruction should be inspectable");

        if (info.op == ANVIL_MIR_OP_SPILL_LOAD) {
            spill_loads++;
            CHECK(info.spill_slot >= 0,
                  "spill load should carry a valid spill slot");
            const anvil_regalloc_assignment_t *assignment =
                anvil_mir_get_assignment(fn, info.def);
            CHECK(assignment_uses_phys(assignment, scratch_regs, 3),
                  "spill load temp should use a reserved scratch register");
            if (i + 1 < anvil_mir_num_instrs(fn)) {
                anvil_mir_instr_info_t next;
                CHECK(anvil_mir_get_instr_info(fn, i + 1, &next),
                      "next instruction after spill load should be inspectable");
                if (next.op == ANVIL_MIR_OP_SPILL_LOAD &&
                    next.block == info.block &&
                    next.def != info.def) {
                    const anvil_regalloc_assignment_t *next_assignment =
                        anvil_mir_get_assignment(fn, next.def);
                    if (assignment && next_assignment &&
                        assignment->phys_reg != next_assignment->phys_reg) {
                        saw_two_adjacent_spill_loads = true;
                    }
                }
            }
        } else if (info.op == ANVIL_MIR_OP_SPILL_STORE) {
            spill_stores++;
            CHECK(info.spill_slot >= 0,
                  "spill store should carry a valid spill slot");
            anvil_mir_vreg_t src = anvil_mir_get_instr_use(fn, i, 0);
            const anvil_regalloc_assignment_t *assignment =
                anvil_mir_get_assignment(fn, src);
            CHECK(assignment_uses_phys(assignment, scratch_regs, 3),
                  "spill store source should use a reserved scratch register");
            saw_store_for_spilled_def = true;
        } else {
            if (info.def < 4 && spilled_before[info.def]) {
                CHECK(false, "normal instruction should not define spilled original vreg");
            }
            for (size_t u = 0; u < info.num_uses; u++) {
                anvil_mir_vreg_t use = anvil_mir_get_instr_use(fn, i, u);
                if (use < 4 && spilled_before[use]) {
                    CHECK(false, "normal instruction should not use spilled original vreg");
                }
            }
        }
    }

    CHECK(spill_loads > 0, "spill materialization should emit spill loads");
    CHECK(spill_stores > 0, "spill materialization should emit spill stores");
    CHECK(saw_two_adjacent_spill_loads,
          "two spilled operands in one instruction should use distinct scratch temps");
    CHECK(saw_store_for_spilled_def,
          "spilled definitions should be stored back to their spill slots");

    for (int slot = 0; slot < (int)anvil_mir_num_spills(fn); slot++) {
        anvil_mir_spill_slot_info_t slot_info;
        CHECK(anvil_mir_get_spill_slot_info(fn, slot, &slot_info),
              "spill slot metadata should be inspectable");
        CHECK(slot_info.reg_class == ANVIL_MIR_REG_GPR &&
              slot_info.size_bits == 64,
              "GPR spill slot should preserve class and size");
    }

    anvil_mir_func_destroy(fn);
}

static void test_materialize_spills_rejects_insufficient_scratch_registers(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_spill_scratch_limit");
    CHECK(fn != NULL, "MachineIR function should be created for scratch limit test");
    if (!fn) return;

    anvil_mir_vreg_t live = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t s0 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t s1 = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t all_uses[] = { live, s0, s1 };
    anvil_mir_vreg_t add_uses[] = { s0, s1 };

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, live, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, s0, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, s1, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, sum, add_uses, 2);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, all_uses, 3);

    int alloc_regs[] = { 0 };
    anvil_regalloc_class_config_t alloc_configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = alloc_regs },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1),
          "scratch limit test should allocate with spills");

    size_t original_instrs = anvil_mir_num_instrs(fn);
    int scratch_regs[] = { 8 };
    anvil_regalloc_class_config_t scratch_configs[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = scratch_regs },
    };
    CHECK(!anvil_mir_materialize_spills(fn, scratch_configs, 1),
          "materialization should reject too few scratch registers");
    CHECK(anvil_mir_num_instrs(fn) == original_instrs,
          "failed materialization should leave instruction stream unchanged");

    anvil_mir_func_destroy(fn);
}

static void test_materialize_spills_counts_bundle_scratch_demand(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_spill_bundle_scratch");
    CHECK(fn != NULL, "MachineIR function should be created for bundle scratch test");
    if (!fn) return;

    anvil_mir_vreg_t live = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t a = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t b = anvil_mir_add_vreg(fn);
    anvil_mir_vreg_t all_uses[] = { live, a, b };
    anvil_mir_vreg_t a_use[] = { a };
    anvil_mir_vreg_t b_use[] = { b };

    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, live, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, a, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, b, NULL, 0);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, all_uses, 3);
    /* The register stays with `live`, the most used per instruction
     * spanned (the spill weight), so both return parts spill. */
    anvil_mir_vreg_t live_use[] = { live };
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, live_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, live_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET_VALUE_PART, ANVIL_MIR_NO_VREG, a_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET_VALUE_PART, ANVIL_MIR_NO_VREG, b_use, 1);
    anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);

    int alloc_regs[] = { 0 };
    anvil_regalloc_class_config_t alloc_configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = alloc_regs } };
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc_configs, 1), "bundle scratch test should allocate with spills");
    CHECK(anvil_mir_get_assignment(fn, a)->spilled && anvil_mir_get_assignment(fn, b)->spilled,
          "both return parts should be spilled");

    /* Each part alone needs one scratch register, but the bundle shares
     * them: two reloads cannot fit in one register. */
    size_t original_instrs = anvil_mir_num_instrs(fn);
    size_t original_vregs = anvil_mir_num_vregs(fn);
    int scratch_regs[] = { 8 };
    anvil_regalloc_class_config_t scratch_configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = scratch_regs } };
    CHECK(!anvil_mir_materialize_spills(fn, scratch_configs, 1),
          "materialization should reject a bundle that needs more scratch registers than exist");
    CHECK(anvil_mir_num_instrs(fn) == original_instrs && anvil_mir_num_vregs(fn) == original_vregs,
          "rejected materialization should leave the function unchanged");

    int two_scratch[] = { 8, 9 };
    scratch_configs[0].num_phys_regs = 2;
    scratch_configs[0].phys_regs = two_scratch;
    CHECK(anvil_mir_materialize_spills(fn, scratch_configs, 1), "two scratch registers should cover the bundle");
    anvil_mir_func_destroy(fn);
}

static void test_materialize_spills_allows_unrelated_fixed_scratch_class(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_cross_class_scratch");
    CHECK(fn != NULL, "cross-class scratch MIR should be created");
    if (!fn) return;

    anvil_mir_vreg_t callee = anvil_mir_add_vreg_ex(
        fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t fp = anvil_mir_add_vreg_ex(
        fn, ANVIL_MIR_REG_FPR, 32);
    anvil_mir_vreg_t fp_use[] = { fp };
    anvil_mir_vreg_t callee_use[] = { callee };
    CHECK(anvil_mir_set_fixed_reg(fn, callee, 11),
          "indirect callee should model fixed scratch GPR R11");
    CHECK(anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, callee, NULL, 0) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_MOV, fp, NULL, 0) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE,
                              ANVIL_MIR_NO_VREG, fp_use, 1) &&
          anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, callee_use, 1, NULL,
                             ANVIL_CC_SYSV, false, 0) &&
          anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET,
                              ANVIL_MIR_NO_VREG, NULL, 0),
          "cross-class scratch regression should build its instruction stream");

    int gpr_alloc[] = { 3 };
    anvil_regalloc_class_config_t alloc[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 1, .phys_regs = gpr_alloc },
        { .reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 0, .phys_regs = NULL },
    };
    CHECK(anvil_regalloc_linear_scan_classes(fn, alloc, 2),
          "cross-class scratch regression should allocate with an FPR spill");
    CHECK(anvil_mir_num_spills(fn) == 1,
          "cross-class scratch regression should have exactly one FPR spill");

    int gpr_scratch[] = { 10, 11, 15 };
    int fpr_scratch[] = { 8, 9, 10 };
    anvil_regalloc_class_config_t scratch[] = {
        { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = gpr_scratch },
        { .reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = 3, .phys_regs = fpr_scratch },
    };
    CHECK(anvil_mir_materialize_spills(fn, scratch, 2),
          "a fixed scratch GPR must not block materializing an unrelated FPR spill");
    CHECK(anvil_mir_verify(fn, NULL, 0),
          "cross-class materialized spill MIR should remain structurally valid");
    anvil_mir_func_destroy(fn);
}

static void test_machine_ir_rejects_non_boolean_compare_and_conditions(void)
{
    anvil_mir_func_t *cmp = anvil_mir_func_create("bad_cmp_width");
    CHECK(cmp != NULL, "bad-width compare MIR should be created");
    if (cmp) {
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(cmp, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(cmp, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t bad = anvil_mir_add_vreg_ex(cmp, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t uses[] = { a, b };
        CHECK(anvil_mir_add_instr_imm(cmp, ANVIL_MIR_OP_MOV, a, 1) &&
              anvil_mir_add_instr_imm(cmp, ANVIL_MIR_OP_MOV, b, 2) &&
              anvil_mir_add_instr(cmp, ANVIL_MIR_OP_CMP_EQ, bad, uses, 2) &&
              anvil_mir_add_instr(cmp, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "bad-width compare stream should build");
        CHECK(!anvil_mir_verify(cmp, NULL, 0),
              "integer compares must define a normalized GPR8 boolean");
        anvil_mir_func_destroy(cmp);
    }

    anvil_mir_func_t *branch = anvil_mir_func_create("bad_branch_width");
    CHECK(branch != NULL, "bad-width branch MIR should be created");
    if (branch) {
        anvil_mir_block_t entry = anvil_mir_current_block(branch);
        anvil_mir_block_t yes = anvil_mir_add_block(branch, "yes");
        anvil_mir_block_t no = anvil_mir_add_block(branch, "no");
        anvil_mir_vreg_t bad = anvil_mir_add_vreg_ex(
            branch, ANVIL_MIR_REG_GPR, 32);
        CHECK(anvil_mir_set_current_block(branch, entry) &&
              anvil_mir_add_instr_imm(branch, ANVIL_MIR_OP_MOV, bad, 1) &&
              anvil_mir_add_cond_branch(branch, bad, yes, no) &&
              anvil_mir_set_current_block(branch, yes) &&
              anvil_mir_add_instr(branch, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0) &&
              anvil_mir_set_current_block(branch, no) &&
              anvil_mir_add_instr(branch, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "bad-width branch stream should build");
        CHECK(!anvil_mir_verify(branch, NULL, 0),
              "conditional branches must consume a GPR8 boolean");
        anvil_mir_func_destroy(branch);
    }

    anvil_mir_func_t *select = anvil_mir_func_create("bad_select_width");
    CHECK(select != NULL, "bad-width select MIR should be created");
    if (select) {
        anvil_mir_vreg_t cond = anvil_mir_add_vreg_ex(
            select, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(select, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(select, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t out = anvil_mir_add_vreg_ex(select, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t uses[] = { cond, a, b };
        CHECK(anvil_mir_add_instr_imm(select, ANVIL_MIR_OP_MOV, cond, 1) &&
              anvil_mir_add_instr_imm(select, ANVIL_MIR_OP_MOV, a, 2) &&
              anvil_mir_add_instr_imm(select, ANVIL_MIR_OP_MOV, b, 3) &&
              anvil_mir_add_instr(select, ANVIL_MIR_OP_SELECT, out, uses, 3) &&
              anvil_mir_add_instr(select, ANVIL_MIR_OP_RET,
                                  ANVIL_MIR_NO_VREG, NULL, 0),
              "bad-width select stream should build");
        CHECK(!anvil_mir_verify(select, NULL, 0),
              "select must consume a GPR8 boolean condition");
        anvil_mir_func_destroy(select);
    }
}

/* x = &slot; *x = 5; call; return *x: an address live across a call that
 * changes registers is recomputed before each reader (the first goes);
 * without the clobber it stays one value. */
static void test_frame_addresses_recomputed_across_calls(void)
{
    for (int clobbered = 0; clobbered <= 1; clobbered++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_frame_addresses");
        int slot = anvil_mir_add_frame_slot(fn, 4, 4);
        anvil_mir_vreg_t x = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t stored[] = { v, x }, loaded[] = { x }, returned[] = { y };
        bool ok = slot >= 0 && anvil_mir_add_frame_addr(fn, x, slot) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, v, 5) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2) &&
                  anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
                  (!clobbered || anvil_mir_set_instr_clobbers(fn, 3, ANVIL_MIR_REG_GPR, 0x3)) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, y, loaded, 1) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, returned, 1);
        CHECK(ok, "frame-address MIR should build");
        char error[256] = { 0 };
        bool valid = anvil_mir_materialize_frame_addresses(fn) && anvil_mir_verify(fn, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "frame addresses: %s\n", error);
        CHECK(valid, "recomputing frame addresses keeps valid MachineIR");
        size_t addresses = 0;
        bool before_readers = true;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info, next;
            if (!anvil_mir_get_instr_info(fn, i, &info) || info.op != ANVIL_MIR_OP_FRAME_ADDR)
                continue;
            addresses++;
            size_t reader = i + 1;
            bool read = anvil_mir_get_instr_info(fn, reader, &next) && (next.op == ANVIL_MIR_OP_LOAD || next.op == ANVIL_MIR_OP_STORE) &&
                        anvil_mir_get_instr_use(fn, reader, next.op == ANVIL_MIR_OP_LOAD ? 0 : 1) == info.def;
            before_readers = before_readers && read && info.frame_slot == slot;
        }
        if (clobbered)
            CHECK(addresses == 2 && before_readers, "each reader of an address live across a call gets its own, just before it");
        else
            CHECK(addresses == 1 && anvil_mir_num_instrs(fn) == 6, "an address no call crosses stays one value");
        anvil_mir_func_destroy(fn);
    }
}

/* a = p (p arrives in register 0); call(a in register 0); call(a in
 * register 0): the first copy into register 0 reads p, which register 0
 * still holds, and prints nothing; the second, after a call clobbering it,
 * copies a back. */
static void test_copies_into_registers_holding_the_value_reuse_them(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_held_registers");
    anvil_mir_vreg_t p = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t first = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t second = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t p_use[] = { p }, a_use[] = { a }, first_use[] = { first }, second_use[] = { second };
    int regs[] = { 0, 1, 2 };
    anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = regs } };
    bool ok = anvil_mir_set_fixed_reg(fn, p, 0) && anvil_mir_set_live_in(fn, p, true) && anvil_mir_set_fixed_reg(fn, first, 0) &&
              anvil_mir_set_fixed_reg(fn, second, 0) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, a, p_use, 1) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, first, a_use, 1) &&
              anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, first_use, 1, "callee", ANVIL_CC_SYSV, false, 0) &&
              anvil_mir_set_instr_clobbers(fn, 2, ANVIL_MIR_REG_GPR, 0x3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, second, a_use, 1) &&
              anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, second_use, 1, "callee", ANVIL_CC_SYSV, false, 0) &&
              anvil_mir_set_instr_clobbers(fn, 4, ANVIL_MIR_REG_GPR, 0x3) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    CHECK(ok, "held-register MIR should build");
    char error[256] = { 0 };
    bool valid = anvil_regalloc_allocate(fn, configs, 1, configs, 0) && anvil_mir_verify(fn, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "held registers: %s\n", error);
    CHECK(valid, "allocation reusing held registers keeps valid MachineIR");
    const anvil_regalloc_assignment_t *kept = anvil_mir_get_assignment(fn, a);
    CHECK(kept && !kept->spilled && kept->phys_reg == 2, "the copy surviving the calls takes the register they keep");
    CHECK(anvil_mir_get_instr_use(fn, 1, 0) == p, "the copy into the register still holding the argument reads it");
    CHECK(anvil_mir_get_instr_use(fn, 3, 0) == a, "after a clobbering call the value is copied back");
    anvil_mir_func_destroy(fn);
}

/* w = sext(v), printed as a copy, v arriving in register 0; then v read
 * for the last time (y = v + v), or redefined in place (v = v + v); then
 * d = w with d in register 0.  Where register 0 still holds the v that w
 * extends, the copy becomes that extension in place; once v changed, it
 * stays a copy of w. */
static void test_copies_of_extensions_reuse_only_their_operand(void)
{
    for (int redefined = 0; redefined <= 1; redefined++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_held_extension");
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t w = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t y = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t d = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t v_use[] = { v }, vv[] = { v, v }, w_use[] = { w }, y_use[] = { y }, d_use[] = { d };
        int regs[] = { 0, 1, 2, 3 };
        anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4, .phys_regs = regs } };
        bool ok = anvil_mir_set_fixed_reg(fn, v, 0) && anvil_mir_set_live_in(fn, v, true) && anvil_mir_set_fixed_reg(fn, y, 2) &&
                  anvil_mir_set_fixed_reg(fn, d, 0) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SEXT, w, v_use, 1) &&
                  anvil_mir_set_instr_prints_copy(fn, 0, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, redefined ? v : y, vv, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_COPY, d, w_use, 1) &&
                  (redefined || anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, y_use, 1)) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, d_use, 1);
        CHECK(ok, "held-extension MIR should build");
        char error[256] = { 0 };
        bool valid = anvil_regalloc_allocate(fn, configs, 1, configs, 0) && anvil_mir_verify(fn, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "held extension: %s\n", error);
        CHECK(valid, "allocation reusing a held extension operand keeps valid MachineIR");
        const anvil_regalloc_assignment_t *wide = anvil_mir_get_assignment(fn, w);
        CHECK(wide && !wide->spilled && wide->phys_reg != 0, "the extension lives beside its operand");
        anvil_mir_instr_info_t info;
        bool extension = anvil_mir_get_instr_info(fn, 2, &info) && info.op == ANVIL_MIR_OP_SEXT && anvil_mir_get_instr_use(fn, 2, 0) == v;
        bool copy = anvil_mir_get_instr_info(fn, 2, &info) && info.op == ANVIL_MIR_OP_COPY && anvil_mir_get_instr_use(fn, 2, 0) == w;
        if (redefined)
            CHECK(copy, "a copy of an extension whose operand changed since stays a copy");
        else
            CHECK(extension, "a copy of an extension into its operand's register becomes the extension");
        anvil_mir_func_destroy(fn);
    }
}

/* A frame slot's address read in a loop leaves it like a constant where
 * no instruction of the loop changes general registers; a loop with a call
 * recomputes it instead (anvil_mir_materialize_frame_addresses). */
static void test_frame_addresses_leave_loops_without_calls(void)
{
    for (int call = 0; call <= 1; call++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_frame_hoist");
        int slot = anvil_mir_add_frame_slot(fn, 4, 4);
        anvil_mir_block_t entry = anvil_mir_current_block(fn);
        anvil_mir_block_t loop = anvil_mir_add_block(fn, "loop");
        anvil_mir_block_t exit = anvil_mir_add_block(fn, "exit");
        anvil_mir_vreg_t n = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), one = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t more = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 8);
        anvil_mir_vreg_t load_uses[] = { address }, keep[] = { value }, step[] = { n, one };
        bool ok = slot >= 0 && anvil_mir_set_current_block(fn, entry) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, n, 10) &&
                  anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, one, 1) && anvil_mir_add_branch(fn, loop) && anvil_mir_set_current_block(fn, loop) &&
                  anvil_mir_add_frame_addr(fn, address, slot) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, value, load_uses, 1) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_KEEPALIVE, ANVIL_MIR_NO_VREG, keep, 1);
        size_t at = anvil_mir_num_instrs(fn);
        ok = ok && (!call || (anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, NULL, 0, "callee", ANVIL_CC_SYSV, false, 0) &&
                              anvil_mir_set_instr_clobbers(fn, at, ANVIL_MIR_REG_GPR, 0x3))) &&
             anvil_mir_add_instr(fn, ANVIL_MIR_OP_SUB, n, step, 2) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_CMP_NE, more, step, 2) &&
             anvil_mir_add_cond_branch(fn, more, loop, exit) && anvil_mir_set_current_block(fn, exit) &&
             anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        CHECK(ok, "frame hoist MIR should build");
        char error[256] = { 0 };
        bool valid = anvil_mir_materialize_frame_addresses(fn) && anvil_mir_hoist_materialized_constants(fn) && anvil_mir_verify(fn, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "frame hoist: %s\n", error);
        CHECK(valid, "hoisting frame addresses keeps valid MachineIR");
        size_t in_loop = 0, outside = 0;
        for (size_t i = 0; i < anvil_mir_num_instrs(fn); i++) {
            anvil_mir_instr_info_t info;
            if (anvil_mir_get_instr_info(fn, i, &info) && info.op == ANVIL_MIR_OP_FRAME_ADDR) {
                in_loop += info.block == loop;
                outside += info.block == entry;
            }
        }
        if (call)
            CHECK(in_loop == 1 && outside == 0, "a frame slot's address stays in a loop with a call");
        else
            CHECK(in_loop == 0 && outside == 1, "a frame slot's address leaves a loop without calls");
        anvil_mir_func_destroy(fn);
    }
}

/* v, fixed in register 3, lives across an instruction whose printer
 * scratch is register 3 (the printer would overwrite v): the allocation
 * refuses it; across scratch in register 4, or read from register 3 as the
 * operand register of the instruction whose scratch it is, the allocation
 * succeeds and verifies. */
static void test_fixed_values_in_printer_scratch(void)
{
    for (int shape = 0; shape < 3; shape++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_scratch_verify");
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64), a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t av[] = {a, v}, bv[] = {b, v};
        int regs[] = {0, 1, 2, 3, 4};
        anvil_regalloc_class_config_t configs[] = {{.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 5, .phys_regs = regs}};
        bool ok = anvil_mir_set_fixed_reg(fn, v, 3) && anvil_mir_set_live_in(fn, v, true) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, a, 5) &&
                  anvil_mir_set_instr_scratch(fn, 0, ANVIL_MIR_REG_GPR, UINT64_C(1) << (shape == 0 ? 3 : 4)) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, b, av, 2) &&
                  (shape != 2 || (anvil_mir_set_instr_scratch(fn, 1, ANVIL_MIR_REG_GPR, UINT64_C(1) << 3) && anvil_mir_set_instr_operand_reg(fn, 1, 1, 3))) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, bv, 1);
        CHECK(ok, "printer-scratch verification MIR should build");
        char error[256] = {0};
        bool allocated = anvil_regalloc_allocate(fn, configs, 1, configs, 0);
        bool valid = allocated && anvil_mir_verify(fn, error, sizeof(error));
        if (shape == 0)
            CHECK(!allocated, "a fixed value live across its register's printer scratch is refused");
        else
            CHECK(valid, shape == 1 ? "printer scratch in another register verifies" : "an operand read from its reader's scratch register verifies");
        anvil_mir_func_destroy(fn);
    }
}

/* q = a / b with the printer's result in register 3 (among its scratch
 * registers): the allocator gives q register 3, which saves the copy out. */
static void test_results_born_in_a_fixed_register_take_it(void)
{
    anvil_mir_func_t *fn = anvil_mir_func_create("mir_result_register");
    anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t q = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
    anvil_mir_vreg_t ab[] = { a, b }, q_use[] = { q };
    int regs[] = { 0, 1, 2, 3, 4 };
    anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 5, .phys_regs = regs } };
    bool ok = anvil_mir_set_fixed_reg(fn, a, 0) && anvil_mir_set_live_in(fn, a, true) && anvil_mir_set_fixed_reg(fn, b, 1) &&
              anvil_mir_set_live_in(fn, b, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SDIV, q, ab, 2) &&
              anvil_mir_set_instr_scratch(fn, 0, ANVIL_MIR_REG_GPR, (1u << 3) | (1u << 4)) && anvil_mir_set_instr_result_reg(fn, 0, 3) &&
              anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, q_use, 1);
    CHECK(ok, "result-register MIR should build");
    anvil_mir_instr_info_t info;
    CHECK(anvil_mir_get_instr_info(fn, 0, &info) && info.result_reg == 3, "the instruction names its result register");
    char error[256] = { 0 };
    bool valid = anvil_regalloc_allocate(fn, configs, 1, configs, 0) && anvil_mir_verify(fn, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "result register: %s\n", error);
    CHECK(valid, "a result in its printer scratch register is a valid assignment");
    const anvil_regalloc_assignment_t *assigned = anvil_mir_get_assignment(fn, q);
    CHECK(assigned && !assigned->spilled && assigned->phys_reg == 3, "the result takes the register the instruction leaves it in");
    CHECK(!anvil_mir_set_instr_result_reg(fn, 1, 0), "an instruction without a result names no result register");
    anvil_mir_func_destroy(fn);
}

/* d = a << c, the count read from register 3 (the printer's scratch), c
 * still read after: named as the operand's register, c lives in 3 through
 * the shift; otherwise the scratch keeps it out. */
static void test_operands_read_from_a_fixed_register_live_there(void)
{
    for (int named = 0; named <= 1; named++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_operand_register");
        anvil_mir_vreg_t a = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t b = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t c = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t d = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t e = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t ab[] = { a, b }, ac[] = { a, c }, dc[] = { d, c }, e_use[] = { e };
        int regs[] = { 0, 1, 2, 3, 4 };
        anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 5, .phys_regs = regs } };
        bool ok = anvil_mir_set_fixed_reg(fn, a, 0) && anvil_mir_set_live_in(fn, a, true) && anvil_mir_set_fixed_reg(fn, b, 1) &&
                  anvil_mir_set_live_in(fn, b, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, c, ab, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_SHL, d, ac, 2) && anvil_mir_set_instr_scratch(fn, 1, ANVIL_MIR_REG_GPR, 1u << 3) &&
                  (!named || anvil_mir_set_instr_operand_reg(fn, 1, 1, 3)) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_ADD, e, dc, 2) &&
                  anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, e_use, 1);
        CHECK(ok, "operand-register MIR should build");
        CHECK(!anvil_mir_set_instr_operand_reg(fn, 1, 2, 3), "an operand register names an operand the instruction has");
        char error[256] = { 0 };
        bool valid = anvil_regalloc_allocate(fn, configs, 1, configs, 0) && anvil_mir_verify(fn, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "operand register: %s\n", error);
        CHECK(valid, "an operand living in the register its reader takes it from is a valid assignment");
        const anvil_regalloc_assignment_t *count = anvil_mir_get_assignment(fn, c);
        CHECK(count && !count->spilled && (count->phys_reg == 3) == (named == 1), "only the named operand lives in its reader's scratch register");
        anvil_mir_func_destroy(fn);
    }
}

/* w = sext(v), v arriving in register 2, printed as a copy (the printer's
 * facts say v is already extended): a copy hint, so w takes register 2
 * too; printed as an extension it takes the first free one. */
static void test_extensions_printed_as_copies_share_registers(void)
{
    for (int copy = 0; copy <= 1; copy++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_extension_copy");
        anvil_mir_vreg_t v = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_vreg_t w = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t v_use[] = { v }, w_use[] = { w };
        int regs[] = { 0, 1, 2 };
        anvil_regalloc_class_config_t configs[] = { { .reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = regs } };
        bool ok = anvil_mir_set_fixed_reg(fn, v, 2) && anvil_mir_set_live_in(fn, v, true) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_SEXT, w, v_use, 1) &&
                  (!copy || anvil_mir_set_instr_prints_copy(fn, 0, true)) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, w_use, 1);
        CHECK(ok, "extension-copy MIR should build");
        CHECK(!anvil_mir_set_instr_prints_copy(fn, 1, true), "only an extension prints as a copy");
        char error[256] = { 0 };
        bool valid = anvil_regalloc_allocate(fn, configs, 1, configs, 0) && anvil_mir_verify(fn, error, sizeof(error));
        CHECK(valid, "allocation with an extension copy hint keeps valid MachineIR");
        const anvil_regalloc_assignment_t *wide = anvil_mir_get_assignment(fn, w);
        CHECK(wide && !wide->spilled && (wide->phys_reg == 2) == (copy == 1), "only the extension printed as a copy takes its source's register");
        anvil_mir_func_destroy(fn);
    }
}

/* A pool's registers: listed, or 0 to n - 1 without a list; membership
 * and the mask read the same set. */
static void test_pool_registers(void)
{
    static const int listed[] = {9, 3, 63};
    anvil_regalloc_class_config_t explicit_pool = {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 3, .phys_regs = listed};
    anvil_regalloc_class_config_t implicit_pool = {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4, .phys_regs = NULL};
    CHECK(anvil_regalloc_config_register(&explicit_pool, 1) == 3 && anvil_regalloc_config_register(&implicit_pool, 2) == 2,
          "a pool's registers come from its list, or are numbered by index without one");
    CHECK(anvil_regalloc_config_has_register(&explicit_pool, 63) && !anvil_regalloc_config_has_register(&explicit_pool, 0) &&
              anvil_regalloc_config_has_register(&implicit_pool, 3) && !anvil_regalloc_config_has_register(&implicit_pool, 4) &&
              !anvil_regalloc_config_has_register(NULL, 0) && !anvil_regalloc_config_has_register(&implicit_pool, -1),
          "pool membership reads the list, the implicit numbering and no pool");
    CHECK(anvil_regalloc_config_mask(&explicit_pool) == ((UINT64_C(1) << 9) | (UINT64_C(1) << 3) | (UINT64_C(1) << 63)) &&
              anvil_regalloc_config_mask(&implicit_pool) == UINT64_C(0xF) && anvil_regalloc_config_mask(NULL) == 0,
          "a pool's mask holds exactly its members");
    static const int bounds[] = {-1, 64, 70, 5};
    anvil_regalloc_class_config_t bounded_pool = {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = 4, .phys_regs = bounds};
    CHECK(anvil_regalloc_config_mask(&bounded_pool) == (UINT64_C(1) << 5) && anvil_regalloc_config_has_register(&bounded_pool, 70) &&
              !anvil_regalloc_config_has_register(&bounded_pool, -1),
          "a mask leaves out listed registers beyond its width, and no negative number is a member");
}

/* A load from a private frame slot after a store of the same bytes in its
 * block becomes a copy of the stored value (a BITCAST from the other
 * register file), and a slot no load reads then loses its stores and its
 * bytes.  Each other shape keeps the load: a narrower load, a store over
 * part of the bytes between, the stored value redefined between, a
 * volatile load, an address that escapes (stored, or passed to a call), a
 * load in another block, a load at another offset, a store through a
 * second address of the slot between, a function keeping its frame memory
 * (unoptimized code). */
static void test_frame_store_forwarding(void)
{
    enum { SAME_CLASS, OTHER_CLASS, NARROWER, OVERLAPPED, REDEFINED, VOLATILE, ESCAPED, CALLED, OTHER_BLOCK, OTHER_OFFSET, SECOND_ADDRESS, KEPT, SHAPES };
    for (int shape = 0; shape < SHAPES; shape++) {
        anvil_mir_func_t *fn = anvil_mir_func_create("mir_frame_forwarding");
        anvil_mir_func_set_keep_frame_memory(fn, shape == KEPT);
        int slot = anvil_mir_add_frame_slot(fn, 16, 8);
        anvil_mir_vreg_t address = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t value = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t part = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 32);
        anvil_mir_reg_class_t reload_class = shape == OTHER_CLASS ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR;
        anvil_mir_vreg_t loaded = anvil_mir_add_vreg_ex(fn, reload_class, shape == NARROWER ? 32 : 64);
        anvil_mir_vreg_t out = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t again = anvil_mir_add_vreg_ex(fn, ANVIL_MIR_REG_GPR, 64);
        anvil_mir_vreg_t again_uses[] = { part, again }, call_uses[] = { address };
        anvil_mir_vreg_t store_uses[] = { value, address }, part_uses[] = { part, address }, load_uses[] = { address };
        anvil_mir_vreg_t out_uses[] = { loaded, out }, escape_uses[] = { address, out };
        const anvil_memory_access_t observed = { .is_volatile = true };
        bool built = slot >= 0 && anvil_mir_add_frame_addr(fn, address, slot) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 7) &&
                     anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, out, 4096) && anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, store_uses, 2);
        if (shape == OVERLAPPED)
            built = built && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, part, 9) &&
                    anvil_mir_add_instr_imm_uses(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, part_uses, 2, 4);
        if (shape == REDEFINED)
            built = built && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, value, 9);
        if (shape == ESCAPED)
            built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, escape_uses, 2);
        if (shape == CALLED)
            built = built && anvil_mir_add_call(fn, ANVIL_MIR_NO_VREG, call_uses, 1, "callee", ANVIL_CC_SYSV, false, 0);
        if (shape == SECOND_ADDRESS)
            built = built && anvil_mir_add_frame_addr(fn, again, slot) && anvil_mir_add_instr_imm(fn, ANVIL_MIR_OP_MOV, part, 9) &&
                    anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, again_uses, 2);
        if (shape == OTHER_BLOCK) {
            anvil_mir_block_t entry = anvil_mir_current_block(fn);
            anvil_mir_block_t next = anvil_mir_add_block(fn, "next");
            built = built && anvil_mir_set_current_block(fn, entry) && anvil_mir_add_branch(fn, next) && anvil_mir_set_current_block(fn, next);
        }
        size_t load_index = anvil_mir_num_instrs(fn);
        built = built && (shape == OTHER_OFFSET ? anvil_mir_add_instr_imm_uses(fn, ANVIL_MIR_OP_LOAD, loaded, load_uses, 1, 8)
                                                : anvil_mir_add_instr(fn, ANVIL_MIR_OP_LOAD, loaded, load_uses, 1));
        if (shape == VOLATILE)
            built = built && anvil_mir_annotate_memory(fn, load_index, &observed);
        built = built && anvil_mir_add_instr(fn, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, out_uses, 2) &&
                anvil_mir_add_instr(fn, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
        CHECK(built, "frame-store forwarding MIR should build");
        char error[256] = { 0 };
        bool valid = built && anvil_mir_verify(fn, error, sizeof(error)) && anvil_mir_optimize_before_allocation(fn, NULL, NULL, NULL) &&
                     anvil_mir_verify(fn, error, sizeof(error));
        if (!valid)
            fprintf(stderr, "shape %d: %s\n", shape, error);
        CHECK(valid, "frame-store forwarding should leave valid MachineIR");
        size_t loads = 0, bitcasts = 0, stores = 0;
        anvil_mir_instr_info_t info;
        for (size_t i = 0; valid && i < anvil_mir_num_instrs(fn) && anvil_mir_get_instr_info(fn, i, &info); i++) {
            loads += info.op == ANVIL_MIR_OP_LOAD;
            bitcasts += info.op == ANVIL_MIR_OP_BITCAST;
            stores += info.op == ANVIL_MIR_OP_STORE;
        }
        anvil_mir_frame_slot_info_t frame = { 0 };
        bool sized = anvil_mir_get_frame_slot_info(fn, slot, &frame);
        if (shape == SAME_CLASS || shape == OTHER_CLASS) {
            CHECK(loads == 0 && stores == 1 && sized && frame.size_bytes == 0, "a load after a store of its bytes should copy the value, the slot dropped");
            CHECK((shape == OTHER_CLASS) == (bitcasts == 1), "a value read into the other register file should be a BITCAST");
        } else {
            CHECK(loads == 1 && sized && frame.size_bytes == 16 && (shape != KEPT || stores == 2),
                  "the load and the slot should stay when the bytes may differ or be observed");
        }
        anvil_mir_func_destroy(fn);
    }
}

int main(void)
{
    test_pool_registers();
    test_narrow_register_for_a_later_narrow_value();
    test_narrow_swap_scales();
    test_frame_store_forwarding();
    test_aliased_registers_share_storage();
    test_aliased_registers_and_reloads();
    test_aliased_registers_in_loop_splits();
    test_linear_scan_shares_registers_in_lifetime_holes();
    test_two_address_holes_and_commutative_hints();
    test_select_prefers_its_own_arm();
    test_class_pressure();
    test_symbol_addresses_leave_loops();
    test_constants_stay_in_side_entered_ranges();
    test_invariants_see_cold_definitions();
    test_natural_loops();
    test_exit_paths_inside_ranges_stay();
    test_invariant_of_hoisted_constant_leaves_loop();
    test_select_reloads_precede_its_compare();
    test_reload_into_result_register();
    test_linear_scan_registerless_without_register_list();
    test_machine_ir_tracks_vregs_and_instructions();
    test_strbuf_failure_is_sticky_and_detach_is_atomic();
    test_machine_ir_tracks_blocks_and_branch_targets();
    test_machine_ir_verifier_accepts_valid_function();
    test_machine_ir_verifier_rejects_unterminated_blocks();
    test_machine_ir_verifier_rejects_register_class_mismatch();
    test_machine_ir_verifier_rejects_use_before_def();
    test_machine_ir_verifier_tracks_definitions_across_diamond();
    test_machine_ir_verifier_rejects_unreachable_and_width_mismatch();
    test_machine_ir_verifier_handles_loops_and_rejects_other();
    test_machine_ir_verifier_models_liveins_and_abi_bundles();
    test_machine_ir_coalesces_redundant_nonfixed_copies();
    test_machine_ir_coalescing_preserves_fixed_register_copies();
    test_machine_ir_coalescing_does_not_cross_nondominating_blocks();
    test_linear_scan_allocates_register_classes_independently();
    test_address_arithmetic_folds_into_accesses();
    test_local_cse_reuses_pure_values_until_redefinition();
    test_local_cse_folds_conversions_of_constants();
    test_block_constants_merge();
    test_frame_addresses_recomputed_across_calls();
    test_copies_into_registers_holding_the_value_reuse_them();
    test_copies_of_extensions_reuse_only_their_operand();
    test_frame_addresses_leave_loops_without_calls();
    test_results_born_in_a_fixed_register_take_it();
    test_operands_read_from_a_fixed_register_live_there();
    test_extensions_printed_as_copies_share_registers();
    test_dead_values_removed();
    test_dead_reads_removed();
    test_address_offset_joins_displacement();
    test_address_folds_through_copies();
    test_address_folding_absorbs_index_extension();
    test_shared_scaled_index_folds_after_cse();
    test_loop_tests_rotate_and_phi_copies_retarget();
    test_linear_scan_respects_fixed_physical_registers();
    test_linear_scan_moves_values_displaced_by_fixed_registers();
    test_linear_scan_uses_explicit_allocatable_register_list();
    test_linear_scan_keeps_narrow_values_in_narrow_registers();
    test_linear_scan_prefers_base_registers_for_addresses();
    test_random_shapes_allocate_narrow_values_and_views();
    test_linear_scan_reuses_expired_registers_without_spills();
    test_linear_scan_marks_spills_when_pressure_exceeds_registers();
    test_linear_scan_extends_loop_carried_values_to_backedge_exit();
    test_split_keeps_return_bundles_contiguous();
    test_incoming_stack_arguments_reload();
    test_enclosed_block_keeps_live_out_ranges();
    test_expensive_constants_compete_by_weight();
    test_reload_takes_a_free_pool_register();
    test_unbundled_select_compare_gets_a_register();
    test_select_compares_are_registerless();
    test_spilled_values_keep_registers_in_loops();
    test_fixed_values_in_printer_scratch();
    test_loop_splits_on_irregular_shapes();
    test_hex_loop_keeps_its_values_in_registers();
    test_systemz_arguments_survive_calls();
    test_linear_scan_keeps_registers_across_clobbers_in_holes();
    test_linear_scan_keeps_operands_out_of_printer_scratch();
    test_cold_calls_split_values_around_them();
    test_cold_calls_keep_partially_preserved_values();
    test_machine_ir_invalidates_allocations_after_new_vreg();
    test_materialize_spills_inserts_loads_stores_and_scratch_temps();
    test_materialize_spills_rejects_insufficient_scratch_registers();
    test_materialize_spills_counts_bundle_scratch_demand();
    test_materialize_spills_allows_unrelated_fixed_scratch_class();
    test_machine_ir_rejects_non_boolean_compare_and_conditions();

    if (failures) {
        fprintf(stderr, "%d MachineIR/regalloc regression test(s) failed\n", failures);
        return 1;
    }

    printf("MachineIR/regalloc regression tests passed\n");
    return 0;
}
