/* Searching printed assembly, for the regression tests. */
#ifndef ANVIL_TESTS_ASM_TEXT_H
#define ANVIL_TESTS_ASM_TEXT_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How many lines of `text` start with `start` and hold `holding` (NULL:
 * any line starting so). */
static inline size_t count_lines(const char *text, const char *start, const char *holding)
{
    size_t count = 0;
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        if (strncmp(line, start, strlen(start)) != 0)
            continue;
        bool holds = !holding;
        for (size_t at = 0; !holds && at + strlen(holding) <= length; at++)
            holds = strncmp(line + at, holding, strlen(holding)) == 0;
        count += holds;
    }
    return count;
}

/* How many times `needle` occurs in `text`, apart from each other (0 for a
 * NULL text or an empty needle). */
static inline size_t count_occurrences(const char *text, const char *needle)
{
    size_t count = 0, length = needle ? strlen(needle) : 0;
    for (const char *at = text && length ? strstr(text, needle) : NULL; at; at = strstr(at + length, needle))
        count++;
    return count;
}

/* Whether a line of `text` starts with `start` and holds `holding`. */
static inline bool has_line(const char *text, const char *start, const char *holding)
{
    return count_lines(text, start, holding) != 0;
}

/* The definition of the label of block `block` in function `function`
 * (anvil_obj_emit_block_label, a local prefix "L" or ".L"): the label, ':'
 * at the start of a line; NULL when absent. */
static inline const char *find_block_label(const char *text, const char *function, const char *block)
{
    char name[256];
    snprintf(name, sizeof(name), "L.%zu%s_%s", strlen(function), function, block);
    size_t length = strlen(name);
    for (const char *at = text; at && (at = strstr(at, name)) != NULL; at += length) {
        const char *line = at != text && at[-1] == '.' ? at - 1 : at;
        if (line != text && line[-1] != '\n')
            continue;
        const char *digit = at + length;
        if (*digit++ != '_' || *digit < '0' || *digit > '9')
            continue;
        while (*digit >= '0' && *digit <= '9')
            digit++;
        if (*digit == ':')
            return at;
    }
    return NULL;
}

static inline bool asm_line_starts(const char *line, const char *prefix)
{
    return strncmp(line, prefix, strlen(prefix)) == 0;
}

static inline bool asm_line_holds(const char *line, size_t length, const char *needle)
{
    size_t needle_length = strlen(needle);
    for (size_t i = 0; i + needle_length <= length; i++)
        if (memcmp(line + i, needle, needle_length) == 0)
            return true;
    return false;
}

/* `text` (a GNU-syntax module) without its debug information: the line
 * table's directives, the labels of the debug entries (their names hold
 * "anvil_debug_") and the debug sections, which run to the next section
 * directive.  NULL when memory runs out. */
static inline char *asm_strip_debug(const char *text)
{
    char *stripped = malloc(strlen(text) + 1), *to = stripped;
    bool in_debug_section = false;
    for (const char *line = text; stripped && *line;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) + 1 : strlen(line);
        if (asm_line_starts(line, "\t.section") || asm_line_starts(line, "\t.text") || asm_line_starts(line, "\t.data") || asm_line_starts(line, "\t.bss") ||
            asm_line_starts(line, "\t.subsections_via_symbols"))
            in_debug_section = asm_line_holds(line, length, "debug_");
        bool file_entry = asm_line_starts(line, "\t.file ") && line[7] >= '0' && line[7] <= '9';
        bool debug = file_entry || asm_line_starts(line, "\t.loc ") || (line[0] != '\t' && asm_line_holds(line, length, "anvil_debug_"));
        if (!in_debug_section && !debug) {
            memcpy(to, line, length);
            to += length;
        }
        line += length;
    }
    if (stripped)
        *to = '\0';
    return stripped;
}

#endif
