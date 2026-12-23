/* MVS save-area linkage over ANVIL caller-owned storage; HLASM syntax. */

#include "../systemz_internal.h"

static void emit_prologue(systemz_emit_t *emit)
{
    systemz_op(emit, "STM", "%s,%s,12(%s)", systemz_gpr(emit, 14), systemz_gpr(emit, 12), systemz_gpr(emit, 13));
    systemz_emit_establish_base(emit);
    systemz_op(emit, "LR", "%s,%s", systemz_gpr(emit, 11), systemz_gpr(emit, 13));
    if (systemz_short_displacement(emit->frame_size)) {
        systemz_op(emit, "LA", "%s,%d(%s%s)", systemz_temp(emit, 2), emit->frame_size, systemz_no_index(emit), systemz_gpr(emit, 13));
    } else {
        systemz_emit_load_imm(emit, 2, emit->frame_size);
        systemz_op(emit, "AR", "%s,%s", systemz_temp(emit, 2), systemz_gpr(emit, 13));
    }
    systemz_mvs_emit_chain(emit, 11, 2, true);
    systemz_op(emit, "LR", "%s,%s", systemz_gpr(emit, 13), systemz_temp(emit, 2));
}

static void emit_epilogue(systemz_emit_t *emit)
{
    systemz_op(emit, "L", "%s,4(%s%s)", systemz_gpr(emit, 13), systemz_no_index(emit), systemz_gpr(emit, 13));
    systemz_op(emit, "L", "%s,12(%s%s)", systemz_temp(emit, 14), systemz_no_index(emit), systemz_gpr(emit, 13));
    /* R0 carries the low word of a pair result: the restore starts past
     * it, at R1's slot (R<n> at 20 + 4 * n). */
    bool pair = emit->ret_low_word != ANVIL_MIR_NO_VREG;
    systemz_op(emit, "LM", "%s,%s,%d(%s)", systemz_temp(emit, pair ? 1 : 0), systemz_gpr(emit, 12), pair ? 24 : 20, systemz_gpr(emit, 13));
    systemz_op(emit, "BR", "%s", systemz_gpr(emit, 14));
}

const systemz_abi_ops_t systemz_mvs_arena_31_abi_ops = {
    .name = "ANVIL MVS arena 31",
    .abi = ANVIL_ABI_MVS,
    SYSTEMZ_MVS_LINKAGE,
    .pair_low_gpr = 0,
    .emit_prologue = emit_prologue,
    .emit_epilogue = emit_epilogue,
};
