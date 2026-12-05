/* Searching printed assembly, for the regression tests. */
#ifndef ANVIL_TESTS_ASM_TEXT_H
#define ANVIL_TESTS_ASM_TEXT_H

#include <stdbool.h>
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

#endif
