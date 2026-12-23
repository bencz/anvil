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

/* DWARF 5, section 7: the tags, attributes, forms, operations and codes
 * the entries use (all of them in DWARF 4 too). */
enum {
    DW_TAG_array_type = 0x01,
    DW_TAG_enumeration_type = 0x04,
    DW_TAG_formal_parameter = 0x05,
    DW_TAG_member = 0x0d,
    DW_TAG_pointer_type = 0x0f,
    DW_TAG_compile_unit = 0x11,
    DW_TAG_structure_type = 0x13,
    DW_TAG_subroutine_type = 0x15,
    DW_TAG_typedef = 0x16,
    DW_TAG_union_type = 0x17,
    DW_TAG_unspecified_parameters = 0x18,
    DW_TAG_subrange_type = 0x21,
    DW_TAG_base_type = 0x24,
    DW_TAG_const_type = 0x26,
    DW_TAG_enumerator = 0x28,
    DW_TAG_subprogram = 0x2e,
    DW_TAG_variable = 0x34,
    DW_TAG_volatile_type = 0x35,
    DW_AT_location = 0x02,
    DW_AT_name = 0x03,
    DW_AT_byte_size = 0x0b,
    DW_AT_bit_size = 0x0d,
    DW_AT_stmt_list = 0x10,
    DW_AT_low_pc = 0x11,
    DW_AT_high_pc = 0x12,
    DW_AT_language = 0x13,
    DW_AT_comp_dir = 0x1b,
    DW_AT_const_value = 0x1c,
    DW_AT_producer = 0x25,
    DW_AT_prototyped = 0x27,
    DW_AT_count = 0x37,
    DW_AT_data_member_location = 0x38,
    DW_AT_decl_file = 0x3a,
    DW_AT_decl_line = 0x3b,
    DW_AT_declaration = 0x3c,
    DW_AT_encoding = 0x3e,
    DW_AT_external = 0x3f,
    DW_AT_type = 0x49,
    DW_AT_decimal_scale = 0x5c,
    DW_AT_decimal_sign = 0x5e,
    DW_AT_digit_count = 0x5f,
    DW_AT_data_bit_offset = 0x6b,
    DW_FORM_addr = 0x01,
    DW_FORM_data2 = 0x05,
    DW_FORM_data4 = 0x06,
    DW_FORM_string = 0x08,
    DW_FORM_data1 = 0x0b,
    DW_FORM_flag = 0x0c,
    DW_FORM_sdata = 0x0d,
    DW_FORM_udata = 0x0f,
    DW_FORM_ref4 = 0x13,
    DW_FORM_sec_offset = 0x17,
    DW_FORM_exprloc = 0x18,
    DW_FORM_flag_present = 0x19,
    DW_OP_addr = 0x03,
    DW_OP_breg0 = 0x70,
    DW_OP_bregx = 0x92,
    DW_UT_compile = 0x01,
    DW_DS_unsigned = 0x01,
    DW_DS_leading_overpunch = 0x02,
    DW_DS_trailing_overpunch = 0x03,
    DW_DS_leading_separate = 0x04,
    DW_DS_trailing_separate = 0x05,
    /* The registers DW_OP_breg0 + n names; past them, DW_OP_bregx. */
    DWARF_BREG_REGISTERS = 32,
};

/* The unit's abbreviations: one per kind of entry and set of attributes. */
typedef enum {
    ABBREV_NONE,
    ABBREV_UNIT,
    ABBREV_UNIT_NO_LANGUAGE,
    ABBREV_FUNCTION,
    ABBREV_FUNCTION_VOID,
    ABBREV_VARIABLE,
    ABBREV_VARIABLE_NO_LOCATION,
    ABBREV_PARAMETER,
    ABBREV_PARAMETER_NO_LOCATION,
    ABBREV_GLOBAL,
    ABBREV_BASE,
    ABBREV_DECIMAL,
    ABBREV_POINTER,
    ABBREV_POINTER_VOID,
    ABBREV_STRUCT,
    ABBREV_STRUCT_ANONYMOUS,
    ABBREV_STRUCT_DECLARATION,
    ABBREV_UNION,
    ABBREV_UNION_ANONYMOUS,
    ABBREV_UNION_DECLARATION,
    ABBREV_MEMBER,
    ABBREV_MEMBER_ANONYMOUS,
    ABBREV_BITFIELD,
    ABBREV_ARRAY,
    ABBREV_SUBRANGE,
    ABBREV_SUBRANGE_UNKNOWN,
    ABBREV_SUBROUTINE,
    ABBREV_SUBROUTINE_VOID,
    ABBREV_PARAMETER_TYPE,
    ABBREV_VARIADIC,
    ABBREV_TYPEDEF,
    ABBREV_CONST,
    ABBREV_VOLATILE,
    ABBREV_ENUM,
    ABBREV_ENUM_ANONYMOUS,
    ABBREV_ENUMERATOR,
    ABBREV_ENUMERATOR_UNSIGNED,
    ABBREV_COUNT
} abbrev_t;

/* Each abbreviation is also printed in variants, under its code plus the
 * variant times ABBREV_COUNT: UNDECLARED, without DW_AT_decl_file and
 * DW_AT_decl_line, for an entry with no source file (DWARF 5 numbers the
 * unit's primary file 0, so no file number means "none"); CHILDLESS, with
 * DW_CHILDREN_no, for an entry that could have children and has none. */
enum { VARIANT_UNDECLARED = 1, VARIANT_CHILDLESS = 2, VARIANT_COUNT = 4 };

enum { ABBREV_MAX_ATTRIBUTES = 8 };

typedef struct {
    unsigned tag;
    bool children;
    /* Attribute and form pairs, ended by a zero pair. */
    unsigned attributes[2 * (ABBREV_MAX_ATTRIBUTES + 1)];
} abbrev_info_t;

#define VARIABLE_ATTRIBUTES DW_AT_name, DW_FORM_string, DW_AT_decl_file, DW_FORM_udata, DW_AT_decl_line, DW_FORM_udata, DW_AT_type, DW_FORM_ref4
#define FUNCTION_ATTRIBUTES                                                                                                                                 \
    DW_AT_name, DW_FORM_string, DW_AT_decl_file, DW_FORM_udata, DW_AT_decl_line, DW_FORM_udata, DW_AT_low_pc, DW_FORM_addr, DW_AT_high_pc, DW_FORM_data4, \
        DW_AT_external, DW_FORM_flag, DW_AT_prototyped, DW_FORM_flag
#define UNIT_HEAD DW_AT_producer, DW_FORM_string
#define UNIT_TAIL                                                                                                                         \
    DW_AT_name, DW_FORM_string, DW_AT_comp_dir, DW_FORM_string, DW_AT_stmt_list, DW_FORM_sec_offset, DW_AT_low_pc, DW_FORM_addr, DW_AT_high_pc, \
        DW_FORM_data4

static const abbrev_info_t abbrevs[ABBREV_COUNT] = {
    [ABBREV_UNIT] = {DW_TAG_compile_unit, true, {UNIT_HEAD, DW_AT_language, DW_FORM_data2, UNIT_TAIL}},
    [ABBREV_UNIT_NO_LANGUAGE] = {DW_TAG_compile_unit, true, {UNIT_HEAD, UNIT_TAIL}},
    [ABBREV_FUNCTION] = {DW_TAG_subprogram, true, {FUNCTION_ATTRIBUTES, DW_AT_type, DW_FORM_ref4}},
    [ABBREV_FUNCTION_VOID] = {DW_TAG_subprogram, true, {FUNCTION_ATTRIBUTES}},
    [ABBREV_VARIABLE] = {DW_TAG_variable, false, {VARIABLE_ATTRIBUTES, DW_AT_location, DW_FORM_exprloc}},
    [ABBREV_VARIABLE_NO_LOCATION] = {DW_TAG_variable, false, {VARIABLE_ATTRIBUTES}},
    [ABBREV_PARAMETER] = {DW_TAG_formal_parameter, false, {VARIABLE_ATTRIBUTES, DW_AT_location, DW_FORM_exprloc}},
    [ABBREV_PARAMETER_NO_LOCATION] = {DW_TAG_formal_parameter, false, {VARIABLE_ATTRIBUTES}},
    [ABBREV_GLOBAL] = {DW_TAG_variable, false, {VARIABLE_ATTRIBUTES, DW_AT_external, DW_FORM_flag, DW_AT_location, DW_FORM_exprloc}},
    [ABBREV_BASE] = {DW_TAG_base_type, false, {DW_AT_name, DW_FORM_string, DW_AT_encoding, DW_FORM_data1, DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_DECIMAL] = {DW_TAG_base_type, false,
                        {DW_AT_name, DW_FORM_string, DW_AT_encoding, DW_FORM_data1, DW_AT_byte_size, DW_FORM_udata, DW_AT_digit_count, DW_FORM_udata,
                         DW_AT_decimal_scale, DW_FORM_sdata, DW_AT_decimal_sign, DW_FORM_data1}},
    [ABBREV_POINTER] = {DW_TAG_pointer_type, false, {DW_AT_byte_size, DW_FORM_data1, DW_AT_type, DW_FORM_ref4}},
    [ABBREV_POINTER_VOID] = {DW_TAG_pointer_type, false, {DW_AT_byte_size, DW_FORM_data1}},
    [ABBREV_STRUCT] = {DW_TAG_structure_type, true, {DW_AT_name, DW_FORM_string, DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_STRUCT_ANONYMOUS] = {DW_TAG_structure_type, true, {DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_STRUCT_DECLARATION] = {DW_TAG_structure_type, false, {DW_AT_name, DW_FORM_string, DW_AT_declaration, DW_FORM_flag_present}},
    [ABBREV_UNION] = {DW_TAG_union_type, true, {DW_AT_name, DW_FORM_string, DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_UNION_ANONYMOUS] = {DW_TAG_union_type, true, {DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_UNION_DECLARATION] = {DW_TAG_union_type, false, {DW_AT_name, DW_FORM_string, DW_AT_declaration, DW_FORM_flag_present}},
    [ABBREV_MEMBER] = {DW_TAG_member, false, {DW_AT_name, DW_FORM_string, DW_AT_type, DW_FORM_ref4, DW_AT_data_member_location, DW_FORM_udata}},
    [ABBREV_MEMBER_ANONYMOUS] = {DW_TAG_member, false, {DW_AT_type, DW_FORM_ref4, DW_AT_data_member_location, DW_FORM_udata}},
    [ABBREV_BITFIELD] = {DW_TAG_member, false,
                         {DW_AT_name, DW_FORM_string, DW_AT_type, DW_FORM_ref4, DW_AT_bit_size, DW_FORM_udata, DW_AT_data_bit_offset, DW_FORM_udata}},
    [ABBREV_ARRAY] = {DW_TAG_array_type, true, {DW_AT_type, DW_FORM_ref4}},
    [ABBREV_SUBRANGE] = {DW_TAG_subrange_type, false, {DW_AT_count, DW_FORM_udata}},
    [ABBREV_SUBRANGE_UNKNOWN] = {DW_TAG_subrange_type, false, {0}},
    [ABBREV_SUBROUTINE] = {DW_TAG_subroutine_type, true, {DW_AT_prototyped, DW_FORM_flag, DW_AT_type, DW_FORM_ref4}},
    [ABBREV_SUBROUTINE_VOID] = {DW_TAG_subroutine_type, true, {DW_AT_prototyped, DW_FORM_flag}},
    [ABBREV_PARAMETER_TYPE] = {DW_TAG_formal_parameter, false, {DW_AT_type, DW_FORM_ref4}},
    [ABBREV_VARIADIC] = {DW_TAG_unspecified_parameters, false, {0}},
    [ABBREV_TYPEDEF] = {DW_TAG_typedef, false, {DW_AT_name, DW_FORM_string, DW_AT_type, DW_FORM_ref4}},
    [ABBREV_CONST] = {DW_TAG_const_type, false, {DW_AT_type, DW_FORM_ref4}},
    [ABBREV_VOLATILE] = {DW_TAG_volatile_type, false, {DW_AT_type, DW_FORM_ref4}},
    [ABBREV_ENUM] = {DW_TAG_enumeration_type, true, {DW_AT_name, DW_FORM_string, DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_ENUM_ANONYMOUS] = {DW_TAG_enumeration_type, true, {DW_AT_byte_size, DW_FORM_udata}},
    [ABBREV_ENUMERATOR] = {DW_TAG_enumerator, false, {DW_AT_name, DW_FORM_string, DW_AT_const_value, DW_FORM_sdata}},
    [ABBREV_ENUMERATOR_UNSIGNED] = {DW_TAG_enumerator, false, {DW_AT_name, DW_FORM_string, DW_AT_const_value, DW_FORM_udata}},
};

/* DW_DS_* of each anvil_debug_decimal_sign_t. */
static const unsigned char decimal_signs[ANVIL_DEBUG_SIGN_COUNT] = {
    [ANVIL_DEBUG_SIGN_NONE] = DW_DS_unsigned,
    [ANVIL_DEBUG_SIGN_LEADING_OVERPUNCH] = DW_DS_leading_overpunch,
    [ANVIL_DEBUG_SIGN_TRAILING_OVERPUNCH] = DW_DS_trailing_overpunch,
    [ANVIL_DEBUG_SIGN_LEADING_SEPARATE] = DW_DS_leading_separate,
    [ANVIL_DEBUG_SIGN_TRAILING_SEPARATE] = DW_DS_trailing_separate,
};

/* DW_ATE_* of each anvil_debug_encoding_t. */
static const unsigned char encodings[] = {
    [ANVIL_DEBUG_ENCODING_SIGNED] = 0x05,
    [ANVIL_DEBUG_ENCODING_UNSIGNED] = 0x07,
    [ANVIL_DEBUG_ENCODING_SIGNED_CHAR] = 0x06,
    [ANVIL_DEBUG_ENCODING_UNSIGNED_CHAR] = 0x08,
    [ANVIL_DEBUG_ENCODING_BOOLEAN] = 0x02,
    [ANVIL_DEBUG_ENCODING_FLOAT] = 0x04,
    [ANVIL_DEBUG_ENCODING_COMPLEX_FLOAT] = 0x03,
    [ANVIL_DEBUG_ENCODING_PACKED_DECIMAL] = 0x0a,
    [ANVIL_DEBUG_ENCODING_NUMERIC_STRING] = 0x0b,
};

/* DW_LANG_* of each anvil_debug_language_t (0: none), and the code a DWARF
 * 4 unit names for one DWARF 5 added (0: none). */
static const struct {
    unsigned short code;
    unsigned short before_5;
} languages[ANVIL_DEBUG_LANG_COUNT] = {
    [ANVIL_DEBUG_LANG_NONE] = {0, 0},
    [ANVIL_DEBUG_LANG_C89] = {0x0001, 0x0001},
    [ANVIL_DEBUG_LANG_C99] = {0x000c, 0x000c},
    [ANVIL_DEBUG_LANG_C11] = {0x001d, 0x000c},
    [ANVIL_DEBUG_LANG_COBOL74] = {0x0005, 0x0005},
    [ANVIL_DEBUG_LANG_COBOL85] = {0x0006, 0x0006},
    [ANVIL_DEBUG_LANG_OTHER] = {0, 0},
    [ANVIL_DEBUG_LANG_CPP] = {0x0004, 0x0004},
    [ANVIL_DEBUG_LANG_CPP03] = {0x0019, 0x0004},
    [ANVIL_DEBUG_LANG_CPP11] = {0x001a, 0x0004},
    [ANVIL_DEBUG_LANG_CPP14] = {0x0021, 0x0004},
    [ANVIL_DEBUG_LANG_OBJC] = {0x0010, 0x0010},
    [ANVIL_DEBUG_LANG_OBJCPP] = {0x0011, 0x0011},
    [ANVIL_DEBUG_LANG_ADA83] = {0x0003, 0x0003},
    [ANVIL_DEBUG_LANG_ADA95] = {0x000d, 0x000d},
    [ANVIL_DEBUG_LANG_FORTRAN77] = {0x0007, 0x0007},
    [ANVIL_DEBUG_LANG_FORTRAN90] = {0x0008, 0x0008},
    [ANVIL_DEBUG_LANG_FORTRAN95] = {0x000e, 0x000e},
    [ANVIL_DEBUG_LANG_FORTRAN03] = {0x0022, 0x000e},
    [ANVIL_DEBUG_LANG_FORTRAN08] = {0x0023, 0x000e},
    [ANVIL_DEBUG_LANG_PASCAL83] = {0x0009, 0x0009},
    [ANVIL_DEBUG_LANG_MODULA2] = {0x000a, 0x000a},
    [ANVIL_DEBUG_LANG_MODULA3] = {0x0017, 0},
    [ANVIL_DEBUG_LANG_PLI] = {0x000f, 0x000f},
    [ANVIL_DEBUG_LANG_JAVA] = {0x000b, 0x000b},
    [ANVIL_DEBUG_LANG_D] = {0x0013, 0x0013},
    [ANVIL_DEBUG_LANG_PYTHON] = {0x0014, 0x0014},
    [ANVIL_DEBUG_LANG_GO] = {0x0016, 0},
    [ANVIL_DEBUG_LANG_RUST] = {0x001c, 0},
    [ANVIL_DEBUG_LANG_SWIFT] = {0x001e, 0},
    [ANVIL_DEBUG_LANG_OCAML] = {0x001b, 0},
    [ANVIL_DEBUG_LANG_HASKELL] = {0x0018, 0},
    [ANVIL_DEBUG_LANG_JULIA] = {0x001f, 0},
};

static void emit_byte(anvil_strbuf_t *out, unsigned value)
{
    anvil_strbuf_appendf(out, "\t.byte %u\n", value & 0xffu);
}

static void emit_uleb(anvil_strbuf_t *out, uint64_t value)
{
    anvil_strbuf_appendf(out, "\t.uleb128 %llu\n", (unsigned long long)value);
}

static void emit_sleb(anvil_strbuf_t *out, int64_t value)
{
    anvil_strbuf_appendf(out, "\t.sleb128 %lld\n", (long long)value);
}

static void emit_string(anvil_strbuf_t *out, const char *text)
{
    anvil_strbuf_append(out, "\t.asciz ");
    anvil_gnu_emit_quoted(out, text);
    anvil_strbuf_append_char(out, '\n');
}

static void emit_abbrev_code(anvil_strbuf_t *out, abbrev_t abbrev)
{
    emit_uleb(out, (uint64_t)abbrev);
}

/* The code of `abbrev`'s variant for an entry declared or not (a source
 * file or none) and with children or not. */
static void emit_variant_code(anvil_strbuf_t *out, abbrev_t abbrev, bool declared, bool children)
{
    unsigned variant = (declared ? 0 : VARIANT_UNDECLARED) | (abbrevs[abbrev].children && !children ? VARIANT_CHILDLESS : 0);
    emit_uleb(out, (uint64_t)abbrev + variant * ABBREV_COUNT);
}

/* The code of `abbrev` for an entry with or without `children`; an entry
 * with children ends them with end_children. */
static void emit_parent_code(anvil_strbuf_t *out, abbrev_t abbrev, bool children)
{
    emit_variant_code(out, abbrev, true, children);
}

static void end_children(anvil_strbuf_t *out, bool children)
{
    if (children)
        emit_byte(out, 0);
}

/* A label of the unit: the format's local prefix, `name`, `number`. */
static void emit_label(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const char *name, unsigned number)
{
    anvil_strbuf_appendf(out, "%s%s%u:\n", unit->globals.format->local_label_prefix, name, number);
}

/* The sizes of the fixed forms: DW_FORM_data2, data4 and ref4, and the
 * unit length and section offsets of a 32-bit DWARF unit. */
enum { DATA2_SIZE = 2, DATA4_SIZE = 4 };

/* `operand` (a number, a label or a difference of labels) in `size` bytes. */
static void emit_data(anvil_strbuf_t *out, size_t size, const char *operand)
{
    anvil_strbuf_appendf(out, "\t%s %s\n", anvil_gnu_size_directive(size), operand);
}

/* The DATA4_SIZE difference `end` - `begin` of two labels with the format's
 * local prefix. */
static void emit_label_difference(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const char *end, const char *begin)
{
    const char *prefix = unit->globals.format->local_label_prefix;
    char operand[160];
    snprintf(operand, sizeof(operand), "%s%s-%s%s", prefix, end, prefix, begin);
    emit_data(out, DATA4_SIZE, operand);
}

/* The DATA4_SIZE length of the code from label `begin` to label `end`; as
 * the assembly-time symbol `name` where the format takes one. */
static void emit_code_length(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const char *end, const char *begin, const char *name)
{
    if (!unit->globals.format->debug_set_lengths) {
        emit_label_difference(unit, out, end, begin);
        return;
    }
    const char *prefix = unit->globals.format->local_label_prefix;
    anvil_strbuf_appendf(out, "\t.set %s%s, %s%s-%s%s\n", prefix, name, prefix, end, prefix, begin);
    char operand[96];
    snprintf(operand, sizeof(operand), "%s%s", prefix, name);
    emit_data(out, DATA4_SIZE, operand);
}

/* DW_FORM_ref4: `type`'s entry, from the unit's start. */
static void emit_type_ref(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const anvil_debug_type_t *type)
{
    char label[64];
    snprintf(label, sizeof(label), "anvil_debug_type%zu", type->index);
    emit_label_difference(unit, out, label, "anvil_debug_info0");
}

/* A target address: `operand`, a label or a number. */
static void emit_address(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const char *operand)
{
    emit_data(out, unit->globals.pointer_size, operand);
}

/* DW_FORM_sec_offset: label `name`0 at the start of its debug section. */
static void emit_section_offset(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const char *name)
{
    if (unit->globals.format->debug_offset)
        anvil_strbuf_appendf(out, "\t%s %s%s0\n", unit->globals.format->debug_offset, unit->globals.format->local_label_prefix, name);
    else
        emit_data(out, DATA4_SIZE, "0");
}

static void emit_section(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const char *name)
{
    anvil_strbuf_appendf(out, unit->globals.format->debug_section, name);
}

static size_t encode_uleb(unsigned char *bytes, uint64_t value)
{
    size_t length = 0;
    do {
        unsigned char byte = value & 0x7f;
        value >>= 7;
        bytes[length++] = (unsigned char)(byte | (value ? 0x80 : 0));
    } while (value);
    return length;
}

static size_t encode_sleb(unsigned char *bytes, int64_t value)
{
    size_t length = 0;
    bool more = true;
    while (more) {
        unsigned char byte = value & 0x7f;
        value >>= 7;
        more = !((value == 0 && !(byte & 0x40)) || (value == -1 && (byte & 0x40)));
        bytes[length++] = (unsigned char)(byte | (more ? 0x80 : 0));
    }
    return length;
}

/* DW_FORM_exprloc: the address `offset` bytes past register `reg`. */
static void emit_register_location(anvil_strbuf_t *out, unsigned reg, int64_t offset)
{
    unsigned char bytes[24];
    size_t length = 0;
    if (reg < DWARF_BREG_REGISTERS) {
        bytes[length++] = (unsigned char)(DW_OP_breg0 + reg);
    } else {
        bytes[length++] = DW_OP_bregx;
        length += encode_uleb(bytes + length, reg);
    }
    length += encode_sleb(bytes + length, offset);
    emit_uleb(out, length);
    for (size_t i = 0; i < length; i++)
        emit_byte(out, bytes[i]);
}

static bool declares(const abbrev_info_t *abbrev)
{
    for (size_t i = 0; abbrev->attributes[i]; i += 2)
        if (abbrev->attributes[i] == DW_AT_decl_file)
            return true;
    return false;
}

/* The code of a declaring abbreviation (one of `declares`) for an entry with
 * or without `children`, its name, and the declaration's file and line when
 * `file` is not 0. */
static void emit_declared_head(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, abbrev_t abbrev, bool children, const char *name, unsigned file,
                               unsigned line)
{
    emit_variant_code(out, abbrev, file != 0, children);
    emit_string(out, name);
    if (file) {
        emit_uleb(out, file - 1 + first_file_number(unit->globals.format));
        emit_uleb(out, line);
    }
}

static void emit_abbrevs(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out)
{
    emit_section(unit, out, "abbrev");
    emit_label(unit, out, "anvil_debug_abbrev", 0);
    for (unsigned code = ABBREV_UNIT; code < VARIANT_COUNT * ABBREV_COUNT; code++) {
        unsigned variant = code / ABBREV_COUNT;
        const abbrev_info_t *abbrev = &abbrevs[code % ABBREV_COUNT];
        bool undeclared = variant & VARIANT_UNDECLARED;
        bool childless = variant & VARIANT_CHILDLESS;
        if (code % ABBREV_COUNT == ABBREV_NONE || (undeclared && !declares(abbrev)) || (childless && !abbrev->children))
            continue;
        emit_uleb(out, code);
        emit_uleb(out, abbrev->tag);
        emit_byte(out, abbrev->children && !childless ? 1 : 0);
        for (size_t i = 0; abbrev->attributes[i]; i += 2) {
            if (undeclared && (abbrev->attributes[i] == DW_AT_decl_file || abbrev->attributes[i] == DW_AT_decl_line))
                continue;
            emit_uleb(out, abbrev->attributes[i]);
            emit_uleb(out, abbrev->attributes[i + 1]);
        }
        emit_byte(out, 0);
        emit_byte(out, 0);
    }
    emit_byte(out, 0);
}

/* An unnamed bit-field is padding, not a member. */
static bool member_described(const anvil_debug_member_t *member)
{
    return member->name || !member->bit_size;
}

static void emit_members(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const anvil_debug_type_t *type)
{
    for (size_t i = 0; i < type->num_members; i++) {
        const anvil_debug_member_t *member = &type->members[i];
        if (!member_described(member))
            continue;
        if (member->bit_size) {
            emit_abbrev_code(out, ABBREV_BITFIELD);
            emit_string(out, member->name);
            emit_type_ref(unit, out, member->type);
            emit_uleb(out, member->bit_size);
            emit_uleb(out, (uint64_t)member->offset * 8 + member->bit_offset);
            continue;
        }
        emit_abbrev_code(out, member->name ? ABBREV_MEMBER : ABBREV_MEMBER_ANONYMOUS);
        if (member->name)
            emit_string(out, member->name);
        emit_type_ref(unit, out, member->type);
        emit_uleb(out, member->offset);
    }
}

static void emit_type(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const anvil_debug_type_t *type)
{
    anvil_strbuf_appendf(out, "%sanvil_debug_type%zu:\n", unit->globals.format->local_label_prefix, type->index);
    switch (type->kind) {
    case ANVIL_DEBUG_TYPE_BASE:
        emit_abbrev_code(out, anvil_debug_encoding_is_decimal(type->encoding) ? ABBREV_DECIMAL : ABBREV_BASE);
        emit_string(out, type->name);
        emit_byte(out, encodings[type->encoding]);
        emit_uleb(out, type->size);
        if (anvil_debug_encoding_is_decimal(type->encoding)) {
            emit_uleb(out, type->digits);
            /* DW_AT_decimal_scale is the power of ten the digits are
             * multiplied by: the API's digits after the point, negated. */
            emit_sleb(out, -(int64_t)type->scale);
            emit_byte(out, decimal_signs[type->sign]);
        }
        return;
    case ANVIL_DEBUG_TYPE_POINTER:
        emit_abbrev_code(out, type->target ? ABBREV_POINTER : ABBREV_POINTER_VOID);
        emit_byte(out, unit->globals.pointer_size);
        if (type->target)
            emit_type_ref(unit, out, type->target);
        return;
    case ANVIL_DEBUG_TYPE_STRUCT:
    case ANVIL_DEBUG_TYPE_UNION: {
        bool is_union = type->kind == ANVIL_DEBUG_TYPE_UNION;
        if (type->name && !type->size && !type->num_members) {
            emit_abbrev_code(out, is_union ? ABBREV_UNION_DECLARATION : ABBREV_STRUCT_DECLARATION);
            emit_string(out, type->name);
            return;
        }
        bool children = false;
        for (size_t i = 0; i < type->num_members && !children; i++)
            children = member_described(&type->members[i]);
        if (type->name) {
            emit_parent_code(out, is_union ? ABBREV_UNION : ABBREV_STRUCT, children);
            emit_string(out, type->name);
        } else {
            emit_parent_code(out, is_union ? ABBREV_UNION_ANONYMOUS : ABBREV_STRUCT_ANONYMOUS, children);
        }
        emit_uleb(out, type->size);
        emit_members(unit, out, type);
        end_children(out, children);
        return;
    }
    case ANVIL_DEBUG_TYPE_ARRAY:
        emit_parent_code(out, ABBREV_ARRAY, true);
        emit_type_ref(unit, out, type->target);
        emit_abbrev_code(out, type->count ? ABBREV_SUBRANGE : ABBREV_SUBRANGE_UNKNOWN);
        if (type->count)
            emit_uleb(out, type->count);
        end_children(out, true);
        return;
    case ANVIL_DEBUG_TYPE_FUNCTION: {
        bool children = type->num_members || type->variadic;
        emit_parent_code(out, type->target ? ABBREV_SUBROUTINE : ABBREV_SUBROUTINE_VOID, children);
        emit_byte(out, type->prototyped);
        if (type->target)
            emit_type_ref(unit, out, type->target);
        for (size_t i = 0; i < type->num_members; i++) {
            emit_abbrev_code(out, ABBREV_PARAMETER_TYPE);
            emit_type_ref(unit, out, type->members[i].type);
        }
        if (type->variadic)
            emit_abbrev_code(out, ABBREV_VARIADIC);
        end_children(out, children);
        return;
    }
    case ANVIL_DEBUG_TYPE_TYPEDEF:
        emit_abbrev_code(out, ABBREV_TYPEDEF);
        emit_string(out, type->name);
        emit_type_ref(unit, out, type->target);
        return;
    case ANVIL_DEBUG_TYPE_CONST:
    case ANVIL_DEBUG_TYPE_VOLATILE:
        emit_abbrev_code(out, type->kind == ANVIL_DEBUG_TYPE_CONST ? ABBREV_CONST : ABBREV_VOLATILE);
        emit_type_ref(unit, out, type->target);
        return;
    case ANVIL_DEBUG_TYPE_ENUM:
        emit_parent_code(out, type->name ? ABBREV_ENUM : ABBREV_ENUM_ANONYMOUS, type->num_members != 0);
        if (type->name)
            emit_string(out, type->name);
        emit_uleb(out, type->size);
        for (size_t i = 0; i < type->num_members; i++) {
            emit_abbrev_code(out, type->is_signed ? ABBREV_ENUMERATOR : ABBREV_ENUMERATOR_UNSIGNED);
            emit_string(out, type->members[i].name);
            if (type->is_signed)
                emit_sleb(out, type->members[i].value);
            else
                emit_uleb(out, (uint64_t)type->members[i].value & anvil_opt_width_mask((unsigned)type->size * 8));
        }
        end_children(out, type->num_members != 0);
        return;
    }
}

/* A variable's code, name, declaration and type (VARIABLE_ATTRIBUTES). */
static void emit_variable_head(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, abbrev_t abbrev, const anvil_debug_variable_t *variable)
{
    emit_declared_head(unit, out, abbrev, false, variable->name, variable->file, variable->line);
    emit_type_ref(unit, out, variable->type);
}

/* A global the module defines (a declared one gets its entry from the
 * module defining it). */
static bool global_described(const anvil_debug_variable_t *variable)
{
    return variable->global && !variable->global->data.global.is_declaration;
}

/* A global of global_described, at its symbol as its data is printed. */
static void emit_global(const anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, const anvil_debug_variable_t *variable)
{
    const anvil_value_t *global = variable->global;
    char symbol[512];
    if (!anvil_gnu_symbol_spelling(symbol, sizeof(symbol), unit->globals.symbol_prefix, global->name, unit->globals.reserved_name)) {
        out->failed = true;
        return;
    }
    emit_variable_head(unit, out, ABBREV_GLOBAL, variable);
    emit_byte(out, global->data.global.linkage != ANVIL_LINK_INTERNAL);
    emit_uleb(out, 1 + unit->globals.pointer_size);
    emit_byte(out, DW_OP_addr);
    emit_address(unit, out, symbol);
}

void anvil_dwarf_module_begin(anvil_dwarf_unit_t *unit, anvil_strbuf_t *out, anvil_module_t *mod, const anvil_gnu_globals_config_t *globals)
{
    *unit = (anvil_dwarf_unit_t){0};
    anvil_strbuf_init(&unit->functions);
    const anvil_obj_format_t *format = globals ? globals->format : NULL;
    if (!module_enabled(mod, format))
        return;
    for (size_t i = 0; i < mod->num_debug_files; i++)
        emit_file(out, format, (unsigned)i + first_file_number(format), &mod->debug_files[i]);
    unit->module = mod;
    unit->globals = *globals;
    mod->debug_unit = unit;
}

void anvil_dwarf_module_abandon(anvil_dwarf_unit_t *unit)
{
    if (unit->module)
        unit->module->debug_unit = NULL;
    unit->module = NULL;
    anvil_strbuf_destroy(&unit->functions);
}

void anvil_dwarf_module_end(anvil_dwarf_unit_t *unit, anvil_strbuf_t *out)
{
    const anvil_module_t *mod = unit->module;
    if (!mod) {
        anvil_dwarf_module_abandon(unit);
        return;
    }
    if (unit->functions.failed)
        out->failed = true;
    emit_abbrevs(unit, out);

    emit_section(unit, out, "info");
    const char *prefix = unit->globals.format->local_label_prefix;
    emit_label(unit, out, "anvil_debug_info", 0);
    emit_label_difference(unit, out, "anvil_debug_info_end0", "anvil_debug_info_unit0");
    emit_label(unit, out, "anvil_debug_info_unit", 0);
    char number[24];
    snprintf(number, sizeof(number), "%u", unit->globals.format->dwarf_version);
    emit_data(out, DATA2_SIZE, number);
    if (unit->globals.format->dwarf_version >= 5) {
        emit_byte(out, DW_UT_compile);
        emit_byte(out, unit->globals.pointer_size);
        emit_section_offset(unit, out, "anvil_debug_abbrev");
    } else {
        emit_section_offset(unit, out, "anvil_debug_abbrev");
        emit_byte(out, unit->globals.pointer_size);
    }

    unsigned short language = unit->globals.format->dwarf_version >= 5 ? languages[mod->debug_language].code : languages[mod->debug_language].before_5;
    const anvil_debug_file_t *primary = &mod->debug_files[0];
    bool children = unit->num_functions || mod->debug_types;
    for (const anvil_debug_variable_t *variable = mod->debug_variables; variable && !children; variable = variable->next)
        children = global_described(variable);
    emit_parent_code(out, language ? ABBREV_UNIT : ABBREV_UNIT_NO_LANGUAGE, children);
    emit_string(out, mod->debug_producer ? mod->debug_producer : "ANVIL");
    if (language) {
        snprintf(number, sizeof(number), "%u", language);
        emit_data(out, DATA2_SIZE, number);
    }
    emit_string(out, primary->name);
    emit_string(out, primary->directory ? primary->directory : ".");
    emit_section_offset(unit, out, "anvil_debug_line");
    /* The functions follow each other in the text section: the unit's
     * range runs from the first one's start to the last one's end. */
    if (unit->num_functions) {
        char first[64];
        char last[64];
        snprintf(first, sizeof(first), "%sanvil_debug_function0", prefix);
        snprintf(last, sizeof(last), "anvil_debug_function_end%u", unit->num_functions - 1);
        emit_address(unit, out, first);
        emit_code_length(unit, out, last, "anvil_debug_function0", "anvil_debug_unit_length0");
    } else {
        emit_address(unit, out, "0");
        emit_data(out, DATA4_SIZE, "0");
    }
    for (const anvil_debug_variable_t *variable = mod->debug_variables; variable; variable = variable->next)
        if (global_described(variable))
            emit_global(unit, out, variable);
    for (const anvil_debug_type_t *type = mod->debug_types; type; type = type->next)
        emit_type(unit, out, type);
    if (unit->functions.data)
        anvil_strbuf_append(out, unit->functions.data);
    end_children(out, children);
    emit_label(unit, out, "anvil_debug_info_end", 0);

    /* The assembler appends the line table its `.loc` rows make. */
    emit_section(unit, out, "line");
    emit_label(unit, out, "anvil_debug_line", 0);
    anvil_dwarf_module_abandon(unit);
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
    lines->unit = source->parent->debug_unit;
    if (lines->unit) {
        lines->function = lines->unit->num_functions++;
        emit_label(lines->unit, out, "anvil_debug_function", lines->function);
    }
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

/* The frame slot lowering gave `variable`'s memory (-1: none, the alloca
 * having been promoted or rewritten). */
static int variable_slot(const anvil_mir_func_t *mir, const anvil_debug_variable_t *variable)
{
    size_t count = anvil_mir_num_frame_slots(mir);
    for (size_t slot = 0; slot < count; slot++) {
        anvil_mir_frame_slot_info_t info;
        if (anvil_mir_get_frame_slot_info(mir, (int)slot, &info) && info.source && info.source == variable->alloca->result)
            return (int)slot;
    }
    return -1;
}

static void emit_local(const anvil_dwarf_lines_t *lines, const anvil_debug_variable_t *variable, anvil_dwarf_slot_location_fn slot_location,
                       const void *printer)
{
    anvil_strbuf_t *out = &lines->unit->functions;
    unsigned reg = 0;
    int64_t offset = 0;
    int slot = variable_slot(lines->mir, variable);
    bool located = slot >= 0 && slot_location && slot_location(printer, slot, &reg, &offset);
    abbrev_t abbrev;
    if (variable->arg_no)
        abbrev = located ? ABBREV_PARAMETER : ABBREV_PARAMETER_NO_LOCATION;
    else
        abbrev = located ? ABBREV_VARIABLE : ABBREV_VARIABLE_NO_LOCATION;
    emit_variable_head(lines->unit, out, abbrev, variable);
    if (located)
        emit_register_location(out, reg, offset);
}

void anvil_dwarf_lines_end(anvil_dwarf_lines_t *lines, anvil_strbuf_t *out, anvil_dwarf_slot_location_fn slot_location, const void *printer)
{
    if (!lines->enabled || !lines->unit)
        return;
    anvil_dwarf_unit_t *unit = lines->unit;
    const anvil_func_t *source = anvil_mir_func_debug_source(lines->mir);
    const char *prefix = unit->globals.format->local_label_prefix;
    emit_label(unit, out, "anvil_debug_function_end", lines->function);

    anvil_strbuf_t *entry = &unit->functions;
    const anvil_debug_type_t *type = source->debug_type;
    const anvil_debug_type_t *result = type ? type->target : NULL;
    /* Declared where the function is, else at its first located line; one
     * without a line has no declaration (the entry row's line 0). */
    anvil_debug_loc_t declared = anvil_debug_loc_known(source->debug_loc) ? source->debug_loc : lines->entry;
    if (!declared.line)
        declared = ANVIL_DEBUG_NO_LOC;
    bool children = source->debug_variables != NULL;
    emit_declared_head(unit, entry, result ? ABBREV_FUNCTION : ABBREV_FUNCTION_VOID, children, source->name, declared.file, declared.line);
    char begin[64];
    snprintf(begin, sizeof(begin), "%sanvil_debug_function%u", prefix, lines->function);
    emit_address(unit, entry, begin);
    char end[64];
    snprintf(end, sizeof(end), "anvil_debug_function_end%u", lines->function);
    char length[64];
    snprintf(length, sizeof(length), "anvil_debug_function_length%u", lines->function);
    emit_code_length(unit, entry, end, begin + strlen(prefix), length);
    emit_byte(entry, anvil_mir_func_linkage(lines->mir) != ANVIL_LINK_INTERNAL);
    emit_byte(entry, type && type->prototyped);
    if (result)
        emit_type_ref(unit, entry, result);
    /* Parameters in their order, then the other locals in declaration order. */
    for (unsigned arg_no = 1; arg_no <= source->num_params; arg_no++)
        for (const anvil_debug_variable_t *variable = source->debug_variables; variable; variable = variable->next_in_func)
            if (variable->arg_no == arg_no)
                emit_local(lines, variable, slot_location, printer);
    for (const anvil_debug_variable_t *variable = source->debug_variables; variable; variable = variable->next_in_func)
        if (!variable->arg_no)
            emit_local(lines, variable, slot_location, printer);
    end_children(entry, children);
}
