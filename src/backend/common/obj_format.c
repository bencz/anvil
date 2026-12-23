#include "obj_format.h"

#include <stdlib.h>
#include <string.h>

const anvil_obj_format_t anvil_obj_format_elf = {
    .name = "ELF",
    .text_section = "\t.text\n",
    .rodata_section = "\t.section .rodata\n",
    .relro_section = "\t.section .data.rel.ro,\"aw\"\n",
    .cstring_section = "\t.section .rodata.str1.1,\"aMS\",@progbits,1\n",
    .literal4_section = "\t.section .rodata.cst4,\"aM\",@progbits,4\n",
    .literal8_section = "\t.section .rodata.cst8,\"aM\",@progbits,8\n",
    .aligned_cstring_section = "\t.section .rodata.str1.%zu,\"aMS\",@progbits,1\n",
    .literal16_section = "\t.section .rodata.cst16,\"aM\",@progbits,16\n",
    .data_section = "\t.data\n",
    .bss_section = "\t.bss\n",
    .local_label_prefix = ".L",
    .symbol_type_size = true,
    .function_type = "@function",
    .plain_bss = true,
    .module_end = "\t.section .note.GNU-stack,\"\",@progbits\n",
    .cfi = true,
    .dwarf_version = 5,
    .debug_section = "\t.section .debug_%s,\"\",@progbits\n",
    .debug_offset = ".long",
    .got_relocations = true,
    /* sh_addralign is a word, so no format limit: a policy, the page size
     * linkers lay data sections out on in practice (64 KiB). */
    .max_alignment = 65536,
};

const anvil_obj_format_t anvil_obj_format_macho = {
    .name = "Mach-O",
    .text_section = "\t.section __TEXT,__text,regular,pure_instructions\n",
    .rodata_section = "\t.section __TEXT,__const\n",
    .relro_section = "\t.section __DATA,__const\n",
    .cstring_section = "\t.section __TEXT,__cstring,cstring_literals\n",
    .literal4_section = "\t.section __TEXT,__literal4,4byte_literals\n",
    .literal8_section = "\t.section __TEXT,__literal8,8byte_literals\n",
    .literal16_section = "\t.section __TEXT,__literal16,16byte_literals\n",
    .data_section = "\t.section __DATA,__data\n",
    .bss_section = "\t.section __DATA,__bss\n",
    .local_label_prefix = "L",
    .symbol_type_size = false,
    .weak_definition = true,
    .comm_align_log2 = true,
    .module_end = "\t.subsections_via_symbols\n",
    .cfi = true,
    /* Apple's tools read DWARF 4 everywhere. */
    .dwarf_version = 4,
    /* dsymutil reads the debug sections of each object. */
    .debug_section = "\t.section __DWARF,__debug_%s,regular,debug\n",
    .debug_set_lengths = true,
    /* A section's alignment is a power of two up to 2^15. */
    .max_alignment = 32768,
};

const anvil_obj_format_t anvil_obj_format_coff = {
    .name = "COFF",
    .text_section = "\t.text\n",
    .rodata_section = "\t.section .rdata,\"dr\"\n",
    .relro_section = "\t.section .rdata,\"dr\"\n",
    .cstring_section = "\t.section .rdata,\"dr\"\n",
    .literal4_section = "\t.section .rdata,\"dr\"\n",
    .literal8_section = "\t.section .rdata,\"dr\"\n",
    .literal16_section = "\t.section .rdata,\"dr\"\n",
    .data_section = "\t.data\n",
    .bss_section = "\t.bss\n",
    .local_label_prefix = ".L",
    .symbol_type_size = false,
    .plain_bss = true,
    .comm_align_log2 = true,
    /* The MinGW toolchains' DWARF (GNU as and LLVM for PE/COFF). */
    .dwarf_version = 4,
    .debug_section = "\t.section .debug_%s,\"dr\"\n",
    .debug_offset = ".secrel32",
    /* IMAGE_SCN_ALIGN_8192BYTES is the largest section alignment. */
    .max_alignment = 8192,
};

void anvil_obj_emit_binding(anvil_strbuf_t *out, const anvil_obj_format_t *format, anvil_linkage_t linkage, const char *symbol)
{
    switch (linkage) {
    case ANVIL_LINK_INTERNAL:
        break;
    case ANVIL_LINK_WEAK:
        if (format->weak_definition)
            anvil_strbuf_appendf(out, "\t.globl %s\n\t.weak_definition %s\n", symbol, symbol);
        else
            anvil_strbuf_appendf(out, "\t.weak %s\n", symbol);
        break;
    default:
        anvil_strbuf_appendf(out, "\t.globl %s\n", symbol);
        break;
    }
}

void anvil_obj_emit_function_type(anvil_strbuf_t *out, const anvil_obj_format_t *format, const char *prefix, const char *name)
{
    if (format->symbol_type_size)
        anvil_strbuf_appendf(out, "\t.type %s%s, %s\n", prefix, name, format->function_type);
}

void anvil_obj_emit_cstring_section(anvil_strbuf_t *out, const anvil_obj_format_t *format, size_t align)
{
    if (align > 1 && format->aligned_cstring_section)
        anvil_strbuf_appendf(out, format->aligned_cstring_section, align);
    else
        anvil_strbuf_append(out, format->cstring_section);
}

void anvil_obj_emit_function_size(anvil_strbuf_t *out, const anvil_obj_format_t *format, const char *prefix, const char *name)
{
    if (format->symbol_type_size)
        anvil_strbuf_appendf(out, "\t.size %s%s, .-%s%s\n", prefix, name, prefix, name);
}

void anvil_obj_emit_align(anvil_strbuf_t *out, size_t align_bytes)
{
    anvil_obj_emit_align_skip(out, align_bytes, 0);
}

void anvil_obj_emit_align_skip(anvil_strbuf_t *out, size_t align_bytes, size_t max_skip)
{
    unsigned log2 = 0;
    while (((size_t)1 << log2) < align_bytes && log2 < 63)
        log2++;
    if (log2 == 0)
        return;
    if (max_skip && max_skip < align_bytes - 1)
        anvil_strbuf_appendf(out, "\t.p2align %u,,%zu\n", log2, max_skip);
    else
        anvil_strbuf_appendf(out, "\t.p2align %u\n", log2);
}

void anvil_obj_emit_module_end(anvil_strbuf_t *out, const anvil_obj_format_t *format)
{
    if (format && format->module_end)
        anvil_strbuf_append(out, format->module_end);
}

anvil_error_t anvil_obj_finish_module(anvil_strbuf_t *code, anvil_strbuf_t *data, const anvil_obj_format_t *format,
                                      char **output, size_t *len)
{
    size_t data_len = 0;
    char *data_str = anvil_strbuf_detach(data, &data_len);
    if (!data_str || code->failed) {
        free(data_str);
        anvil_strbuf_destroy(code);
        return ANVIL_ERR_NOMEM;
    }
    anvil_strbuf_append(code, data_str);
    free(data_str);
    anvil_obj_emit_module_end(code, format);
    if (code->failed) {
        anvil_strbuf_destroy(code);
        return ANVIL_ERR_NOMEM;
    }
    *output = anvil_strbuf_detach(code, len);
    return *output ? ANVIL_OK : ANVIL_ERR_NOMEM;
}

bool anvil_obj_emit_block_label(anvil_strbuf_t *out, const char *prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block)
{
    anvil_mir_block_info_t info;
    if (!anvil_mir_get_block_info(mir, block, &info))
        return false;
    const char *function = anvil_mir_func_name(mir);
    anvil_strbuf_appendf(out, "%s.%zu%s_", prefix, strlen(function), function);
    for (const char *c = info.name && info.name[0] ? info.name : "block"; *c; c++)
        anvil_strbuf_append_char(out, anvil_symbol_char(*c, false) ? *c : '_');
    anvil_strbuf_appendf(out, "_%u", (unsigned)block);
    return true;
}
