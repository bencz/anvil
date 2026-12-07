/* Searching printed assembly, for the regression tests. */
#ifndef ANVIL_TESTS_ASM_TEXT_H
#define ANVIL_TESTS_ASM_TEXT_H

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* Whether a line of `text` starts with `start` and holds `holding` (NULL:
 * any line starting so). */
static inline bool has_line(const char *text, const char *start, const char *holding)
{
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        if (strncmp(line, start, strlen(start)) != 0)
            continue;
        if (!holding)
            return true;
        for (size_t at = 0; at + strlen(holding) <= length; at++)
            if (strncmp(line + at, holding, strlen(holding)) == 0)
                return true;
    }
    return false;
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

#endif
