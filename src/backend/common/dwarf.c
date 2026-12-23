#include "dwarf.h"
#include "gnu_data.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether code generation of `mod` in `format` carries debug information:
 * the module has debug files and the format's assemblers take DWARF. */
static bool module_enabled(const anvil_module_t *mod, const anvil_obj_format_t *format)
{
    return mod && format && format->dwarf_version && mod->num_debug_files;
}

/* A DWARF 5 line table numbers its files from 0, the unit's primary file,
 * whose directory is the compilation directory: the module's first file,
 * and takes each file's directory apart.  Earlier versions number them
 * from 1, each one path. */
static bool dwarf5_files(const anvil_obj_format_t *format)
{
    return format->dwarf_version >= 5;
}

static unsigned first_file_number(const anvil_obj_format_t *format)
{
    return dwarf5_files(format) ? 0 : 1;
}

static bool absolute_path(const char *name)
{
    return name[0] == '/' || name[0] == '\\' || (isalpha((unsigned char)name[0]) && name[1] == ':');
}

/* DWARF 5: `.file N "directory" "name"`, file 0 with the compilation
 * directory "." when it has none.  Earlier versions: `.file N "path"`, the
 * directory joined to a relative name (the assemblers take one string
 * there) with the directory's own separator: a backslash for a directory
 * that has one and no slash. */
static void emit_file(anvil_strbuf_t *out, const anvil_obj_format_t *format, unsigned number, const anvil_debug_file_t *file)
{
    const char *directory = file->directory;
    anvil_strbuf_appendf(out, "\t.file %u ", number);
    if (dwarf5_files(format)) {
        if (directory || number == 0) {
            anvil_gnu_emit_quoted(out, directory ? directory : ".");
            anvil_strbuf_append_char(out, ' ');
        }
        anvil_gnu_emit_quoted(out, file->name);
    } else if (directory && !absolute_path(file->name)) {
        size_t length = strlen(directory), name_length = strlen(file->name);
        char *path = malloc(length + name_length + 2);
        if (!path) {
            out->failed = true;
            return;
        }
        memcpy(path, directory, length);
        if (directory[length - 1] != '/' && directory[length - 1] != '\\')
            path[length++] = strchr(directory, '\\') && !strchr(directory, '/') ? '\\' : '/';
        memcpy(path + length, file->name, name_length + 1);
        anvil_gnu_emit_quoted(out, path);
        free(path);
    } else {
        anvil_gnu_emit_quoted(out, file->name);
    }
    anvil_strbuf_append_char(out, '\n');
}

void anvil_dwarf_module_begin(anvil_strbuf_t *out, const anvil_module_t *mod, const anvil_obj_format_t *format)
{
    if (!module_enabled(mod, format))
        return;
    for (size_t i = 0; i < mod->num_debug_files; i++)
        emit_file(out, format, (unsigned)i + first_file_number(format), &mod->debug_files[i]);
}

/* `.loc file line column`, with prologue_end when `marks`; its text in
 * `row` (ANVIL_DWARF_ROW_MAX bytes) when not NULL. */
static size_t emit_row(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, anvil_debug_loc_t loc, bool marks, char *row)
{
    char text[ANVIL_DWARF_ROW_MAX];
    int length = snprintf(text, sizeof(text), "\t.loc %u %u %u%s\n", loc.file - 1 + lines->first_file, loc.line, loc.column, marks ? " prologue_end" : "");
    if (length <= 0 || (size_t)length >= sizeof(text)) {
        out->failed = true;
        return 0;
    }
    anvil_strbuf_append(out, text);
    if (row)
        memcpy(row, text, (size_t)length + 1);
    lines->last = loc;
    if (marks)
        lines->prologue_end = false;
    return (size_t)length;
}

/* An instruction's location, none when it names a file the module does not
 * hold (MachineIR built through the API is not checked against it). */
static anvil_debug_loc_t instr_loc(const anvil_dwarf_lines_t *lines, size_t index)
{
    anvil_debug_loc_t loc = anvil_mir_instr_debug_loc(lines->mir, index);
    return anvil_debug_loc_valid(lines->module, loc) ? loc : ANVIL_DEBUG_NO_LOC;
}

void anvil_dwarf_lines_begin(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, const anvil_obj_format_t *format, const anvil_mir_func_t *mir)
{
    const anvil_func_t *source = anvil_mir_func_debug_source(mir);
    *lines = (anvil_dwarf_lines_t){.mir = mir, .enabled = source && module_enabled(source->parent, format), .entry_block = true};
    if (!lines->enabled)
        return;
    lines->module = source->parent;
    lines->first_file = first_file_number(format);
    lines->entry = source->debug_loc;
    for (size_t index = 0; !anvil_debug_loc_known(lines->entry) && index < anvil_mir_num_instrs(mir); index++)
        lines->entry = instr_loc(lines, index);
    /* A function with no location at all: no line, rather than the row of
     * the function printed before it. */
    if (!anvil_debug_loc_known(lines->entry))
        lines->entry = (anvil_debug_loc_t){1, 0, 0};
    emit_row(lines, out, lines->entry, false, NULL);
    lines->prologue_end = true;
}

void anvil_dwarf_lines_block(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, bool frame_entry)
{
    if (!lines->enabled)
        return;
    lines->block_start = !lines->entry_block && !frame_entry;
    lines->entry_block = false;
    if (frame_entry && anvil_debug_loc_known(lines->entry) && !anvil_debug_loc_equal(lines->entry, lines->last))
        emit_row(lines, out, lines->entry, false, NULL);
}

void anvil_dwarf_lines_instr(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, size_t index)
{
    lines->pending = false;
    lines->printing = out->len;
    if (!lines->enabled)
        return;
    anvil_debug_loc_t loc = instr_loc(lines, index);
    if (!anvil_debug_loc_known(loc)) {
        if (!lines->block_start || !anvil_debug_loc_known(lines->last) || lines->last.line == 0)
            return;
        loc = (anvil_debug_loc_t){lines->last.file, 0, 0};
    }
    bool marks = lines->prologue_end && loc.line != 0 && !anvil_debug_loc_equal(loc, lines->entry);
    if (!marks && anvil_debug_loc_equal(loc, lines->last))
        return;
    lines->pending_last = lines->last;
    lines->pending_prologue_end = lines->prologue_end;
    lines->pending_length = emit_row(lines, out, loc, marks, lines->pending_row);
    lines->pending = lines->pending_length != 0;
    lines->printing = out->len;
}

void anvil_dwarf_lines_instr_done(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out)
{
    if (!lines->enabled || out->failed)
        return;
    /* Nothing after the row (a fold may have rewritten text before it). */
    size_t length = lines->pending_length;
    if (lines->pending && out->len >= length && memcmp(out->data + out->len - length, lines->pending_row, length) == 0) {
        out->len -= length;
        out->data[out->len] = '\0';
        lines->last = lines->pending_last;
        lines->prologue_end = lines->pending_prologue_end;
    } else if (out->len != lines->printing) {
        lines->block_start = false;
    }
    lines->pending = false;
}
