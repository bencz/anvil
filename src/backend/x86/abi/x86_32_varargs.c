/*
 * ANVIL - i386 variadic arguments.
 *
 * Every 32-bit x86 convention passes unnamed arguments on the stack in
 * 4-byte slots (8 for 64-bit values), so va_list is a pointer to the next
 * slot on all platforms.
 */

#include "../x86_32_internal.h"
#include "../../common/va_cursor.h"

/* 4-byte slots; aggregates are stack copies of their rounded size. */
anvil_value_t *anvil_x86_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    static const anvil_va_cursor_rules_t rules = {4, false, NULL, NULL, NULL};
    return anvil_va_cursor_arg(be->ctx, &rules, storage, type, "i386", name);
}

/* The cursor is the whole va_list. */
anvil_value_t *anvil_x86_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name)
{
    return anvil_va_cursor_copy(be->ctx, cursor, "i386", name);
}

bool anvil_x86_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor)
{
    return anvil_va_cursor_copy_into(be->ctx, destination, cursor, "i386");
}
