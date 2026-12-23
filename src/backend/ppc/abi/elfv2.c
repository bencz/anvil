#include "../ppc_internal.h"
#include "../../common/obj_format.h"
#include "../../common/abi_layout.h"

/* ISA 3.1 PC-relative code (ELFv2 ABI 1.5, ppc_pc_relative) keeps no TOC
 * pointer: symbols are addressed from the instruction, calls are `bl
 * sym@notoc` with no TOC restore after them (the linker's stub sets r12 for
 * a callee that needs r2), and a function that calls, which may so change
 * r2, says so with `.localentry name, 1` (one entry point, r2 not
 * preserved); one that does not keeps r2 and needs no marking. */
static void emit_function_header(ppc_mir_emit_t *emit)
{
    const char *name = anvil_mir_func_name(emit->mir);

    anvil_strbuf_append(&emit->code, "\t.abiversion 2\n");
    anvil_strbuf_append(&emit->code, "\t.text\n");
    anvil_obj_emit_binding(&emit->code, &anvil_obj_format_elf, anvil_mir_func_linkage(emit->mir), name);
    anvil_strbuf_appendf(&emit->code, "\t.type %s, @function\n", name);
    anvil_strbuf_appendf(&emit->code, "%s:\n", name);
    anvil_dwarf_lines_begin(&emit->lines, &emit->code, &anvil_obj_format_elf, emit->mir);
    /* A function that never reads r2 has one entry point. */
    if (!emit->uses_toc)
        return;
    if (ppc_pc_relative(emit->desc, emit->features)) {
        if (emit->calls)
            anvil_strbuf_appendf(&emit->code, "\t.localentry %s, 1\n", name);
        return;
    }
    anvil_strbuf_append(&emit->code, "0:\taddis %r2, %r12, (.TOC.-0b)@ha\n");
    anvil_strbuf_append(&emit->code, "\taddi %r2, %r2, (.TOC.-0b)@l\n");
    anvil_strbuf_appendf(&emit->code, "\t.localentry %s, .-0b\n", name);
}

/* The linker routes calls to other modules through a stub that saves and
 * restores the TOC (the nop's slot), position-independent or not. */
static void emit_direct_call(ppc_mir_emit_t *emit, const char *symbol, bool via_got)
{
    (void)via_got;
    if (ppc_pc_relative(emit->desc, emit->features))
        anvil_strbuf_appendf(&emit->code, "\tbl %s@notoc\n", symbol);
    else
        anvil_strbuf_appendf(&emit->code, "\tbl %s\n\tnop\n", symbol);
}

/* The callee's global entry derives its TOC from r12; ours is kept in this
 * frame's TOC save slot across the call. */
static void emit_indirect_call(ppc_mir_emit_t *emit, const char *target_reg)
{
    unsigned toc = emit->desc->toc_save_offset;
    bool keep_toc = !ppc_pc_relative(emit->desc, emit->features);
    if (keep_toc)
        anvil_strbuf_appendf(&emit->code, "\tstd %%r2, %u(%%r1)\n", toc);
    if (strcmp(target_reg, "%r12") != 0)
        anvil_strbuf_appendf(&emit->code, "\tmr %%r12, %s\n", target_reg);
    anvil_strbuf_append(&emit->code, "\tmtctr %r12\n");
    anvil_strbuf_append(&emit->code, "\tbctrl\n");
    if (keep_toc)
        anvil_strbuf_appendf(&emit->code, "\tld %%r2, %u(%%r1)\n", toc);
}

/* pla (paddi from the instruction's own address) or, for a symbol another
 * module may define, pld of its GOT entry. */
static void emit_symbol_address(ppc_mir_emit_t *emit, int dst, const char *symbol, int64_t addend, bool got)
{
    if (!ppc_pc_relative(emit->desc, emit->features)) {
        ppc_elf64_emit_symbol_address(emit, dst, symbol, addend, got);
        return;
    }
    if (got) {
        anvil_strbuf_appendf(&emit->code, "\tpld %s, %s@got@pcrel\n", ppc_gpr_names[dst], symbol);
        if (addend)
            ppc_emit_addi_large(emit, dst, dst, addend);
        return;
    }
    anvil_strbuf_appendf(&emit->code, "\tpla %s, ", ppc_gpr_names[dst]);
    ppc_symbol_operand(emit, symbol, addend, "@pcrel\n");
}

/* 64-bit ELF ABI v2: homogeneous floating aggregates of up to eight members
 * travel in FPRs; other arguments are their memory image in the parameter
 * save area (and r3-r10); other results of up to 16 bytes come back in
 * r3/r4, larger ones through a hidden pointer. */
static bool classify_aggregate(anvil_type_t *type, bool is_return, ppc_agg_plan_t *plan)
{
    if (!ppc_agg_plan_init(type, plan))
        return false;

    size_t count = 0;
    anvil_type_t *base = anvil_abi_homogeneous_float(type, &count);
    if (base && count <= 8) {
        plan->placement = PPC_AGG_REGS;
        plan->fp = true;
        plan->slot_align = 8;
        plan->num_parts = (unsigned)count;
        for (unsigned i = 0; i < count; i++)
            plan->parts[i] = (anvil_agg_part_t){true, (unsigned)base->size, (unsigned)(i * base->size), 0};
        return true;
    }
    if (!is_return) {
        plan->placement = PPC_AGG_IMAGE;
        return true;
    }
    if (type->size > 16) {
        plan->placement = PPC_AGG_INDIRECT;
        return true;
    }
    static const anvil_agg_target_t ppc64le = {8, false};
    plan->placement = PPC_AGG_REGS;
    plan->num_parts = type->size > 8 ? 2 : 1;
    for (unsigned i = 0; i < plan->num_parts; i++)
        plan->parts[i] = anvil_agg_chunk(type->size, 8 * i, ppc64le);
    return true;
}

const ppc_abi_ops_t ppc_elfv2_abi_ops = {
    .call_gpr_clobbers = UINT64_C(1) | (UINT64_C(0x3ff) << 3),
    .call_fpr_clobbers = (UINT64_C(1) << PPC_FIRST_NONVOLATILE) - 1,
    .call_vector_clobbers = (UINT64_C(1) << PPC_FIRST_NONVOLATILE_VECTOR) - 1,
    .vector_save_alignment = 16,
    .add_va_start = ppc_elf64_add_va_start,
    .emit_va_register_save = ppc_elf64_emit_va_register_save,
    .emit_va_start = ppc_elf64_emit_va_start,
    .build_va_arg = ppc_elf64_build_va_arg,
    .build_va_copy = ppc_cursor_va_copy,
    .build_va_copy_into = ppc_cursor_va_copy_into,
    .name = "PowerPC ELFV2",
    .result_extend_bits = 64,
    .arg_extend_bits = 64,
    .abi = ANVIL_ABI_SYSV,
    .syntax = ANVIL_SYNTAX_GAS,
    .emit_function_header = emit_function_header,
    .emit_direct_call = emit_direct_call,
    .emit_symbol_address = emit_symbol_address,
    .symbol_high_base = "%r2",
    .symbol_high = "@toc@ha",
    .symbol_low = "@toc@l",
    .pc_relative_features = ANVIL_FEATURE_PPC_PCREL,
    .emit_indirect_call = emit_indirect_call,
    .classify_aggregate = classify_aggregate,
    .assign_word = ppc_elf64_assign_word,
    .assign_fpr = ppc_elf64_assign_fpr,
    .assign_pair = NULL,
    .unnamed_fp_in_gprs = true,
    .variadic_save_area = 64,
    .emit_variadic_call_setup = NULL,
    .sibling_calls = true,
    .sibling_shares_toc = true,
    .runtime_helpers = &anvil_libgcc_helpers,
};
