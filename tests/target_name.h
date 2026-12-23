/* The target names of the runtime drivers' command lines. */
#ifndef ANVIL_TESTS_TARGET_NAME_H
#define ANVIL_TESTS_TARGET_NAME_H

#include <stdbool.h>
#include <string.h>

/* Whether `argument` names the target `name`, alone or followed by '-' and
 * a CPU model's name (*cpu: that name, or NULL when none follows). */
static inline bool target_name_matches(const char *argument, const char *name, const char **cpu)
{
    size_t length = strlen(name);
    if (strncmp(argument, name, length) != 0 || (argument[length] && argument[length] != '-'))
        return false;
    *cpu = argument[length] ? argument + length + 1 : NULL;
    return true;
}

#endif
