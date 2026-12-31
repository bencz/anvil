/* Object-file format policy for GNU-syntax printers: section names, label
 * spelling and directives.  Backends pick a descriptor from their ABI or
 * platform instead of branching on the format in printing code. */
#ifndef ANVIL_BACKEND_OBJ_FORMAT_H
#define ANVIL_BACKEND_OBJ_FORMAT_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct anvil_obj_format {
    const char *name;
    const char *text_section;      /* executable code */
    const char *rodata_section;    /* read-only data */
    const char *relro_section;     /* read-only data the loader relocates */
    const char *cstring_section;   /* NUL-terminated string literals */
    const char *literal4_section;  /* 4-byte constants (literal pools) */
    const char *literal8_section;  /* 8-byte constants */
    /* The string section of literals aligned past a byte: a template taking
     * the alignment (ELF names the mergeable section by it), NULL where
     * cstring_section takes any alignment. */
    const char *aligned_cstring_section;
    const char *literal16_section; /* 16-byte constants (SIMD masks) */
    const char *data_section;
    const char *bss_section;
    const char *local_label_prefix;
    bool symbol_type_size;         /* `.type`/`.size` directives (ELF) */
    const char *function_type;     /* `.type`'s operand for a function */
    bool weak_definition;          /* weak = `.globl` + `.weak_definition` (Mach-O) */
    bool plain_bss;                /* zero-fill section takes ordinary data directives */
    const char *module_end;        /* trailer (ELF: non-executable stack note) */
    bool cfi;                      /* DWARF call-frame directives (`.cfi_*`) */
    /* The guard page the system grows a thread's stack by, committed when
     * touched (Windows: one page), so code never moves the stack pointer a
     * page or more below what it last touched; 0: any access grows it. */
    int stack_guard_page;
    /* The DWARF version of the debug information (dwarf.h) the format's
     * assemblers take: 5 has the `.file 0` primary file; 0: none. */
    unsigned dwarf_version;
    /* A debug section's directive, `%s` its name without `.debug_`. */
    const char *debug_section;
    /* The directive of an offset into a debug section that the linker
     * relocates as it joins the objects' sections (ELF `.long`, COFF
     * `.secrel32`); NULL where the debugger reads the debug sections from
     * each object, which holds one unit: the offset within the object. */
    const char *debug_offset;
    /* A code range's length in the debug data is an assembly-time symbol
     * (`.set`): a label difference across the subsections that
     * `.subsections_via_symbols` makes of each symbol's code would be a
     * relocation pair the debugger does not resolve within one object. */
    bool debug_set_lengths;
    bool comm_align_log2;          /* `.comm` alignment as a power of two */
    bool got_relocations;          /* sym@GOT / sym@GOTOFF / _GLOBAL_OFFSET_TABLE_ (ELF) */
    size_t max_alignment;          /* the largest alignment ANVIL gives data in the format (a format limit, or for ELF a policy) */
    /* The characters a symbol's spelling holds beyond letters, digits, '_',
     * '.' and '$' (COFF: the '@' of the stdcall and fastcall decorations);
     * NULL: none. */
    const char *symbol_chars;
} anvil_obj_format_t;

extern const anvil_obj_format_t anvil_obj_format_elf;
extern const anvil_obj_format_t anvil_obj_format_macho;
extern const anvil_obj_format_t anvil_obj_format_coff;

/* `.p2align log2(align)`: one spelling every GNU-compatible assembler reads
 * the same way on every format (unlike `.align`). */
void anvil_obj_emit_align(anvil_strbuf_t *out, size_t align_bytes);
/* The same padding at most `max_skip` bytes (`.p2align log2,,max_skip`; 0,
 * or a bound no padding reaches: any). */
void anvil_obj_emit_align_skip(anvil_strbuf_t *out, size_t align_bytes, size_t max_skip);

/* The binding directives for a defined symbol: `.globl` for external and
 * common, the format's weak form for weak, nothing for internal. */
void anvil_obj_emit_binding(anvil_strbuf_t *out, const anvil_obj_format_t *format, anvil_linkage_t linkage, const char *symbol);
/* A block's label: the local-label prefix, '.', the length of the
 * function's name and the name, '_', the block's name (a character no symbol
 * holds made '_', anvil_symbol_char), '_' and the block's index.  The length
 * and the trailing index make it unique across the module (function `f`
 * block `a_b` and function `f_a` block `b` differ), and the '.' sets it apart
 * from the printers' other local labels, which start with the function's
 * name.  False when the block does not exist. */
bool anvil_obj_emit_block_label(anvil_strbuf_t *out, const char *prefix, const anvil_mir_func_t *mir, anvil_mir_block_t block);

/* A function's `.type` (before its label) and `.size` (after its code),
 * where the format records them (ELF). */
void anvil_obj_emit_function_type(anvil_strbuf_t *out, const anvil_obj_format_t *format, const char *prefix, const char *name);
void anvil_obj_emit_function_size(anvil_strbuf_t *out, const anvil_obj_format_t *format, const char *prefix, const char *name);

/* The section of string literals aligned to `align` bytes. */
void anvil_obj_emit_cstring_section(anvil_strbuf_t *out, const anvil_obj_format_t *format, size_t align);

/* The format's module trailer. */
void anvil_obj_emit_module_end(anvil_strbuf_t *out, const anvil_obj_format_t *format);

/* Code, then data, then the trailer, as one module; consumes both buffers.
 * The names are spelled as anvil_obj_quote_extended_names says, its text
 * allocated through `ctx`. */
anvil_error_t anvil_obj_finish_module(anvil_ctx_t *ctx, anvil_strbuf_t *code, anvil_strbuf_t *data, const anvil_obj_format_t *format,
                                      char **output, size_t *len);
/* A printer's finished text (a module or one function's): `code`, consumed,
 * with its names spelled as anvil_obj_quote_extended_names says (`ctx` and
 * `mir` as there). */
anvil_error_t anvil_obj_finish_text(anvil_ctx_t *ctx, const anvil_mir_func_t *mir, anvil_strbuf_t *code, const anvil_obj_format_t *format,
                                    bool parenthesize_operands, char **output, size_t *len);

/* A symbol name may hold bytes of U+0080 and above (a front end's UTF-8,
 * anvil_symbol_name_check); GNU as and LLVM's assemblers read a name of
 * other characters than their identifier characters (letters, digits, '_',
 * '.', '$', the format's symbol_chars) in double quotes.  Printers write
 * names as they are, and their finished text (`*text`, `*len` bytes, NULL
 * `len`: up to its NUL) gets each maximal run of those characters and
 * such bytes that holds one of the bytes in double quotes: the symbol, a
 * prefix ('_', ".L") and the local labels derived from it, wherever they
 * stand (definitions, operands, directives, debug data).  Text in double
 * quotes stays as it is (a run never takes a leading '$', an immediate's
 * mark), so the text of a function, which its MIR printer finishes, passes
 * again unchanged within its module's.  `parenthesize_operands`: a quoted
 * name in an instruction's operand (not on a directive's line, which starts
 * with '.', nor a label definition, followed by ':') also goes in
 * parentheses, for an assembler that reads a quoted operand only so.  The
 * quoted text is allocated through `mir` (anvil_mir_calloc: a public MIR
 * printer's text), or without it through `ctx` (anvil_ctx_malloc, NULL:
 * none), so an injected failure reaches it.  False, leaving `*text` as it
 * was, when out of memory. */
bool anvil_obj_quote_extended_names(anvil_ctx_t *ctx, const anvil_mir_func_t *mir, const anvil_obj_format_t *format, bool parenthesize_operands,
                                    char **text, size_t *len);

#endif
