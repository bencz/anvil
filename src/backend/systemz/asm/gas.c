/* The GNU assembler's syntax of the SystemZ printer's statements, for the
 * Linux s390x ELF ABI: %r<n>/%f<n> registers, D(B) without an index,
 * lowercase mnemonics, .L local labels, and the function's literal pool
 * laid out after its code (as HLASM's LTORG would lay it out), which LARL
 * bases in R12. */

#include "../systemz_internal.h"
#include "../../common/asm_addend.h"
#include "../../common/gnu_data.h"

#include <ctype.h>

/* LARL addresses halfwords: data the code addresses is 2-aligned.  A
 * function starts on a doubleword, as an HLASM control section does. */
enum { GAS_DATA_ALIGN = 2, GAS_FUNCTION_ALIGN = 8 };

/* A source symbol as GNU as reads it: as written, quoted when it would
 * read as a register (R1, F2). */
static bool gas_symbol_name(char *dest, size_t max_len, const char *src, bool gccmvs)
{
    (void)gccmvs;
    if (!dest || max_len == 0)
        return false;
    if (!src || !src[0])
        src = "anon";
    bool register_like = (src[0] == 'R' || src[0] == 'F') && src[1];
    for (size_t i = 1; register_like && src[i]; i++)
        register_like = isdigit((unsigned char)src[i]) != 0;
    int written = snprintf(dest, max_len, register_like ? "\"%s\"" : "%s", src);
    return written >= 0 && (size_t)written < max_len;
}

/* .L, the name's length, the name, '.': unique per function, as
 * anvil_obj_emit_block_label's labels are. */
static bool gas_local_prefix(char *dest, size_t len, const char *function_label, const char *source_name)
{
    (void)function_label;
    int written = snprintf(dest, len, "%s%zu%s.", anvil_obj_format_elf.local_label_prefix, strlen(source_name), source_name);
    return written >= 0 && (size_t)written < len;
}

static void gas_instruction(anvil_strbuf_t *out, const char *mnemonic, const char *operands)
{
    if (operands[0])
        anvil_strbuf_appendf(out, "\t%s\t%s\n", mnemonic, operands);
    else
        anvil_strbuf_appendf(out, "\t%s\n", mnemonic);
}

static void gas_label(anvil_strbuf_t *out, const char *label, const char *remark)
{
    (void)remark;
    anvil_strbuf_appendf(out, "%s:\n", label);
}

/* Literal `index`: its entry's offset in the pool, from the base. */
static bool gas_literal_operand(const systemz_emit_t *emit, size_t index, char *dest, size_t len)
{
    int written = snprintf(dest, len, "%sP%zu-%sLIT(%s)", emit->local_prefix, index, emit->local_prefix, systemz_gpr(emit, emit->desc->base_reg));
    return written >= 0 && (size_t)written < len;
}

static void gas_base_register(systemz_emit_t *emit, const char *label, int reg)
{
    (void)emit;
    (void)label;
    (void)reg;
}

static void gas_address_constant(systemz_emit_t *emit, const char *label)
{
    anvil_strbuf_appendf(&emit->code, "\t%s\t%s\n", anvil_gnu_size_directive(emit->desc->ptr_size), label);
}

static void gas_function_begin(systemz_emit_t *emit)
{
    const anvil_obj_format_t *format = emit->desc->asm_ops->format;
    anvil_strbuf_append(&emit->code, format->text_section);
    anvil_obj_emit_binding(&emit->code, format, anvil_mir_func_linkage(emit->mir), emit->func_label);
    anvil_obj_emit_function_type(&emit->code, format, "", emit->func_label);
    anvil_obj_emit_align(&emit->code, GAS_FUNCTION_ALIGN);
    systemz_label(emit, emit->func_label);
    systemz_cfi(emit, "startproc");
}

/* anvil_dwarf_slot_location_fn: the slot at its offset from the frame
 * base (a general register's DWARF number is its own), which the prologue
 * sets before the body runs. */
static bool gas_slot_location(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset)
{
    const systemz_emit_t *emit = printer;
    if (slot < 0 || (size_t)slot >= emit->num_frame_offsets)
        return false;
    *dwarf_register = (unsigned)emit->frame_reg;
    *offset = emit->frame_offsets[slot];
    return true;
}

/* The pool (by size, doublewords first, from a doubleword: each entry
 * aligned to its size as HLASM aligns literals), the function's size and
 * its string literals. */
static void gas_function_end(systemz_emit_t *emit)
{
    anvil_strbuf_t *out = &emit->code;
    if (emit->literal_base || emit->num_literals) {
        size_t *order = anvil_ctx_malloc(emit->ctx, (emit->num_literals ? emit->num_literals : 1) * sizeof(*order));
        if (!order) {
            out->failed = true;
            return;
        }
        systemz_literal_order(emit, order);
        anvil_obj_emit_align(out, SYSTEMZ_POOL_ALIGN);
        anvil_strbuf_appendf(out, "%sLIT:\n", emit->local_prefix);
        for (size_t i = 0; i < emit->num_literals; i++) {
            const systemz_literal_t *literal = &emit->literals[order[i]];
            const char *directive = anvil_gnu_size_directive(literal->bytes);
            char addend[ANVIL_ASM_ADDEND_SIZE];
            if (!directive) {
                out->failed = true;
                break;
            }
            anvil_strbuf_appendf(out, "%sP%zu:\n", emit->local_prefix, order[i]);
            if (literal->kind == SYSTEMZ_LITERAL_INTEGER)
                anvil_strbuf_appendf(out, "\t%s\t%lld\n", directive, (long long)literal->value);
            else if (literal->kind == SYSTEMZ_LITERAL_BITS)
                anvil_strbuf_appendf(out, "\t%s\t0x%llx\n", directive, (unsigned long long)literal->value);
            else
                anvil_strbuf_appendf(out, "\t%s\t%s%s\n", directive, literal->symbol, anvil_asm_addend(addend, literal->value));
        }
        free(order);
    }
    const anvil_obj_format_t *format = emit->desc->asm_ops->format;
    anvil_dwarf_lines_end(&emit->lines, out, gas_slot_location, emit);
    anvil_obj_emit_function_size(out, format, "", emit->func_label);
    systemz_cfi(emit, "endproc");
    if (!anvil_gnu_emit_mir_strings(out, emit->mir, format, GAS_DATA_ALIGN))
        out->failed = true;
}

const systemz_syntax_t systemz_gas_syntax = {
    .gpr_names = {"%r0", "%r1", "%r2", "%r3", "%r4", "%r5", "%r6", "%r7", "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15"},
    .fpr_names = {"%f0", "%f1", "%f2", "%f3", "%f4", "%f5", "%f6", "%f7", "%f8", "%f9", "%f10", "%f11", "%f12", "%f13", "%f14", "%f15"},
    .vr_names = {"%v0",  "%v1",  "%v2",  "%v3",  "%v4",  "%v5",  "%v6",  "%v7",  "%v8",  "%v9",  "%v10", "%v11", "%v12", "%v13", "%v14", "%v15",
                 "%v16", "%v17", "%v18", "%v19", "%v20", "%v21", "%v22", "%v23", "%v24", "%v25", "%v26", "%v27", "%v28", "%v29", "%v30", "%v31"},
    .no_index = "",
    .lowercase_mnemonics = true,
    .long_branch_prefix = "JG",
    .long_branch = "JG",
    .local_prefix = gas_local_prefix,
    .instruction = gas_instruction,
    .label = gas_label,
    .literal_operand = gas_literal_operand,
    .base_register = gas_base_register,
    .address_constant = gas_address_constant,
    .function_begin = gas_function_begin,
    .function_end = gas_function_end,
};

static anvil_gnu_globals_config_t gas_globals_config(size_t pointer_size)
{
    return (anvil_gnu_globals_config_t){
        .format = &anvil_obj_format_elf,
        .symbol_prefix = "",
        .pointer_size = pointer_size,
        .min_alignment = GAS_DATA_ALIGN,
    };
}

static bool gas_emit_globals(const anvil_mainframe_target_desc_t *desc, anvil_strbuf_t *out, anvil_module_t *mod, anvil_fp_format_t fp_format,
                             size_t pointer_size)
{
    (void)desc;
    (void)fp_format;
    anvil_gnu_globals_config_t config = gas_globals_config(pointer_size);
    return anvil_gnu_emit_globals(out, mod, &config);
}

static bool gas_module_begin(anvil_strbuf_t *out, anvil_module_t *mod, const anvil_mainframe_target_desc_t *desc, anvil_dwarf_unit_t *unit)
{
    anvil_strbuf_appendf(out, "# Generated by ANVIL for %s\n", desc->name);
    anvil_gnu_globals_config_t config = gas_globals_config((size_t)desc->ptr_size);
    anvil_dwarf_module_begin(unit, out, mod, &config);
    return true;
}

static void gas_module_end(anvil_strbuf_t *out, anvil_dwarf_unit_t *unit)
{
    anvil_dwarf_module_end(unit, out);
    anvil_obj_emit_module_end(out, &anvil_obj_format_elf);
}

const systemz_asm_ops_t systemz_gas_ops = {
    .name = "GNU as",
    .syntax = ANVIL_SYNTAX_GAS,
    .spelling = &systemz_gas_syntax,
    .emit_globals = gas_emit_globals,
    .emit_module_begin = gas_module_begin,
    .emit_module_end = gas_module_end,
    .symbol_name = gas_symbol_name,
    .format = &anvil_obj_format_elf,
};
