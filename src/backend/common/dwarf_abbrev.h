/* The abbreviation table of the entries dwarf.c prints, for dwarf.c and
 * its regression test (which checks the codes the entries take). */
#ifndef ANVIL_BACKEND_DWARF_ABBREV_H
#define ANVIL_BACKEND_DWARF_ABBREV_H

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

#endif
