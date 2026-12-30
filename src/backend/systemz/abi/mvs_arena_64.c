/* MVS save-area linkage over ANVIL caller-owned storage; HLASM syntax. */

#include "../systemz_internal.h"

/* The arena's 64-bit save area: the 72-byte area's words as doublewords
 * (no NAB: the arena's next frame starts at a fixed distance). */
static const systemz_save_area_t arena_save_area_64 = {8, 16, 24, 40, -1, false};

static void emit_prologue(systemz_emit_t *emit)
{
    systemz_op(emit, "STMG", "%s,%s,%d(%s)", systemz_gpr(emit, 14), systemz_gpr(emit, 12), emit->desc->abi_ops->save_area->r14, systemz_gpr(emit, 13));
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

const systemz_abi_ops_t systemz_mvs_arena_64_abi_ops = {
    .name = "ANVIL MVS arena 64",
    .abi = ANVIL_ABI_MVS,
    SYSTEMZ_MVS_LINKAGE,
    .pair_low_gpr = -1,
    .emit_prologue = emit_prologue,
    .emit_epilogue = systemz_mvs_emit_return,
    .save_area = &arena_save_area_64,
};
