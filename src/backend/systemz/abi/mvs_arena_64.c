/* MVS save-area linkage over ANVIL caller-owned storage; HLASM syntax. */

#include "../systemz_internal.h"

static void emit_prologue(systemz_emit_t *emit)
{
    systemz_op(emit, "STMG", "%s,%s,24(%s)", systemz_gpr(emit, 14), systemz_gpr(emit, 12), systemz_gpr(emit, 13));
    systemz_emit_establish_base(emit);
    systemz_op(emit, "LGR", "%s,%s", systemz_gpr(emit, 11), systemz_gpr(emit, 13));
    if (systemz_short_displacement(emit->frame_size)) {
        systemz_op(emit, "LA", "%s,%d(%s%s)", systemz_temp(emit, 2), emit->frame_size, systemz_no_index(emit), systemz_gpr(emit, 13));
    } else {
        systemz_emit_load_imm(emit, 2, emit->frame_size);
        systemz_op(emit, "AGR", "%s,%s", systemz_temp(emit, 2), systemz_gpr(emit, 13));
    }
    systemz_mvs_emit_chain(emit, 11, 2, true);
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
    .pair_low_gpr = -1,
    .emit_prologue = emit_prologue,
    .emit_epilogue = emit_epilogue,
};
