/* Source-level debug information for the GNU-syntax printers, written as
 * assembler directives (doc/BACKENDS.md, "Debug Information"): the line
 * table through `.file` and `.loc`, which the assembler encodes.  What a
 * format's assemblers take comes from its descriptor (obj_format.h); a
 * printer calls these hooks at its function's entry label, at each block's
 * label, and before and after each instruction. */
#ifndef ANVIL_BACKEND_DWARF_H
#define ANVIL_BACKEND_DWARF_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "obj_format.h"

/* The module's file table (`.file`), before any function. */
void anvil_dwarf_module_begin(anvil_strbuf_t *out, const anvil_module_t *mod, const anvil_obj_format_t *format);

/* The longest `.loc` row: three numbers and prologue_end. */
enum { ANVIL_DWARF_ROW_MAX = 64 };

/* A function's line state while a printer prints it. */
typedef struct {
    const anvil_mir_func_t *mir;
    const anvil_module_t *module; /* the module whose files the rows name */
    bool enabled;
    unsigned first_file;     /* the line table's number of the module's file 1 */
    anvil_debug_loc_t entry; /* the function's entry row */
    anvil_debug_loc_t last;  /* the row last printed */
    bool prologue_end;       /* the next row other than the entry's marks the prologue's end */
    bool entry_block;        /* no block label printed yet */
    bool block_start;        /* nothing printed since a block's label */
    size_t printing;         /* the text's length when the instruction began printing */
    /* The row anvil_dwarf_lines_instr printed for the instruction being
     * printed, and the state before it: taken back when the instruction
     * prints nothing after it. */
    bool pending;
    char pending_row[ANVIL_DWARF_ROW_MAX];
    size_t pending_length;
    anvil_debug_loc_t pending_last;
    bool pending_prologue_end;
} anvil_dwarf_lines_t;

/* At the function's entry label: the row of its prologue (the function's
 * declaration, or the location of its first located instruction in
 * MachineIR order; line 0 of the module's first file for a function
 * without locations).  The first row with
 * another location ends the prologue (`prologue_end`), whatever block it
 * is in: a function whose first blocks run without a frame sets it up past
 * that point, and a debugger stops there on every path. */
void anvil_dwarf_lines_begin(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, const anvil_obj_format_t *format, const anvil_mir_func_t *mir);
/* After a block's label, before anything the printer prints for the block:
 * an instruction without a location at its start gets a row of line 0 (no
 * source line) instead of the row of the block printed before it, which
 * need not run before it; `frame_entry`, the frame block of a function
 * whose first blocks run without one, prints the entry row for the frame's
 * setup, which the block's unlocated instructions continue. */
void anvil_dwarf_lines_block(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, bool frame_entry);
/* Before MachineIR instruction `index` prints: its row when it differs
 * from the last printed (a location naming a file the module does not hold
 * counts as none). */
void anvil_dwarf_lines_instr(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, size_t index);
/* After it printed (and after anything that compares the text's length
 * with the length before it): a row it printed nothing after is taken back,
 * so the next instruction's row starts where it is. */
void anvil_dwarf_lines_instr_done(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out);

#endif
