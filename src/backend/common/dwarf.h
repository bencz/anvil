/* Source-level debug information for the GNU-syntax printers, written as
 * assembler directives (doc/BACKENDS.md, "Debug Information"): the line
 * table through `.file` and `.loc`, which the assembler encodes, and the
 * debug information entries (`.debug_info`, `.debug_abbrev`): the compile
 * unit, its functions, variables and types.  What a format's assemblers
 * take comes from its descriptor (obj_format.h).  Module code generation
 * opens a unit before its functions and closes it after its data; a
 * printer calls the line hooks at its function's entry label, at each
 * block's label, before and after each instruction, and at its end. */
#ifndef ANVIL_BACKEND_DWARF_H
#define ANVIL_BACKEND_DWARF_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "gnu_data.h"
#include "obj_format.h"

/* A module's compile unit while its code is generated. */
typedef struct anvil_dwarf_unit {
    anvil_module_t *module;             /* NULL: the module carries no debug information */
    anvil_gnu_globals_config_t globals; /* how the module's data is printed: its format, symbols and address size */
    anvil_strbuf_t functions;           /* the functions' entries, in printing order */
    unsigned num_functions;
} anvil_dwarf_unit_t;

/* Before any function: the module's file table (`.file`), and the unit the
 * printers add their functions to (the module's `debug_unit` until
 * anvil_dwarf_module_end or anvil_dwarf_module_abandon).  `globals` (NULL:
 * no debug information) is the configuration the module's data is printed
 * with. */
void anvil_dwarf_module_begin(anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, anvil_module_t *mod, const anvil_gnu_globals_config_t *globals);
/* After the module's code and data: the unit's debug sections. */
void anvil_dwarf_module_end(anvil_dwarf_unit_t *unit, anvil_strbuf_t *out);
/* When code generation fails before the end. */
void anvil_dwarf_module_abandon(anvil_dwarf_unit_t *unit);

/* Where the unit of `mir`'s module stands (its functions' count and
 * entries).  A printer that prints a function more than once, until its
 * layout settles, takes the unit back there before each printing, so the
 * function's number and entry are the kept printing's. */
typedef struct {
    unsigned num_functions;
    size_t length;
} anvil_dwarf_mark_t;
anvil_dwarf_mark_t anvil_dwarf_mark(const anvil_mir_func_t *mir);
void anvil_dwarf_rewind(const anvil_mir_func_t *mir, anvil_dwarf_mark_t mark);

/* Where a printer keeps frame slot `slot` once the frame is set up: the
 * address `offset` bytes past DWARF register `dwarf_register`.  False when
 * it cannot tell. */
typedef bool (*anvil_dwarf_slot_location_fn)(const void *printer, int slot, unsigned *dwarf_register, int64_t *offset);

/* The longest `.loc` row: three numbers and prologue_end. */
enum { ANVIL_DWARF_ROW_MAX = 64 };

/* A function's line state while a printer prints it. */
typedef struct {
    const anvil_mir_func_t *mir;
    const anvil_module_t *module; /* the module whose files the rows name */
    anvil_dwarf_unit_t *unit;     /* the unit its entry goes to (NULL: none) */
    unsigned function;            /* its number in the unit (labels) */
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
/* After the function's last instruction (and anything that rewrites its
 * code), before its trailer: the end of its address range, and its entry
 * with its variables, each located through `slot_location` from the frame
 * slot lowering gave it. */
void anvil_dwarf_lines_end(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, anvil_dwarf_slot_location_fn slot_location, const void *printer);

#endif
