/* MVS save-area linkage over ANVIL caller-owned storage; HLASM syntax. */

#include "../systemz_internal.h"

static void emit_prologue(systemz_emit_t *emit)
{
    systemz_op(emit, "STMG", "%s,%s,24(%s)", systemz_gpr(emit, 14), systemz_gpr(emit, 12), systemz_gpr(emit, 13));
    systemz_emit_establish_base(emit);
    systemz_mvs_emit_frame_base(emit);
    if (systemz_short_displacement(emit->frame_size)) {
        systemz_load_address(emit, systemz_temp(emit, 2), emit->frame_size, NULL, systemz_gpr(emit, 13));
    } else {
        systemz_emit_load_imm(emit, 2, emit->frame_size);
        systemz_op(emit, "AGR", "%s,%s", systemz_temp(emit, 2), systemz_gpr(emit, 13));
    }
    /* The save area is R13's still. */
    systemz_mvs_emit_chain(emit, emit->realign ? SYSTEMZ_MVS_SAVE_AREA : SYSTEMZ_MVS_FRAME_BASE, 2, true);
    systemz_op(emit, "LGR", "%s,%s", systemz_gpr(emit, 13), systemz_temp(emit, 2));
}

static void emit_epilogue(systemz_emit_t *emit)
{
    systemz_op(emit, "LG", "%s,8(%s%s)", systemz_gpr(emit, 13), systemz_no_index(emit), systemz_gpr(emit, 13));
    systemz_op(emit, "LG", "%s,24(%s%s)", systemz_temp(emit, 14), systemz_no_index(emit), systemz_gpr(emit, 13));
    systemz_op(emit, "LMG", "%s,%s,40(%s)", systemz_temp(emit, 0), systemz_gpr(emit, 12), systemz_gpr(emit, 13));
    systemz_op(emit, "BR", "%s", systemz_gpr(emit, 14));
}

const systemz_abi_ops_t systemz_mvs_arena_64_abi_ops = {
    .name = "ANVIL MVS arena 64",
    .abi = ANVIL_ABI_MVS,
    SYSTEMZ_MVS_LINKAGE,
    .realigns_frame = true,
    .pair_low_gpr = -1,
    .emit_prologue = emit_prologue,
    .emit_epilogue = emit_epilogue,
};
