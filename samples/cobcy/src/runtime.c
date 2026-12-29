/* coblib's entry points as ANVIL declarations.  Each signature mirrors its
 * C prototype in coblib/cob.h: 'v' void, 'i' int32_t, 'l' int64_t, 'p'
 * any pointer.  A routine that ends the run is noreturn and cold; one that
 * only computes on the memory its pointer arguments reach (the decimal
 * arithmetic of coblib/numeric.c, which reads no other memory but its
 * constant tables) carries those effects, the others every effect. */
#include "codegen.h"

#include <string.h>

typedef struct runtime_signature {
    const char *name;
    const char *result;
    const char *params;
    bool no_return;
    unsigned argument_effects; /* the effects of a routine touching only its arguments' memory; 0: every effect */
} runtime_signature;

enum { ARGUMENT_UPDATE = ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY };

static const runtime_signature signatures[RT_COUNT] = {
    [RT_FINISH] = { "cob_finish", "v", "", false },
    [RT_STOP_RUN] = { "cob_stop_run", "v", "i", true },
    [RT_FATAL] = { "cob_fatal", "v", "p", true },
    [RT_GET_INT] = { "cob_get_int", "l", "p", false },
    [RT_SET_INT] = { "cob_set_int", "i", "plii", false },
    [RT_DECIMAL_SET_FIELD] = { "cob_decimal_set_field", "v", "pp", false },
    [RT_DECIMAL_SET_INT] = { "cob_decimal_set_int", "v", "pli", false, ANVIL_EFFECT_WRITE_MEMORY },
    [RT_DECIMAL_ADD] = { "cob_decimal_add", "v", "pp", false, ARGUMENT_UPDATE },
    [RT_DECIMAL_SUBTRACT] = { "cob_decimal_subtract", "v", "pp", false, ARGUMENT_UPDATE },
    [RT_DECIMAL_MULTIPLY] = { "cob_decimal_multiply", "v", "pp", false, ARGUMENT_UPDATE },
    [RT_DECIMAL_DIVIDE] = { "cob_decimal_divide", "v", "ppi", false, ARGUMENT_UPDATE },
    [RT_DECIMAL_POWER] = { "cob_decimal_power", "v", "pp", false },
    [RT_DECIMAL_RESCALE] = { "cob_decimal_rescale", "v", "pii", false, ARGUMENT_UPDATE },
    [RT_DECIMAL_COMPARE] = { "cob_decimal_compare", "i", "pp", false },
    [RT_DECIMAL_GET_FIELD] = { "cob_decimal_get_field", "i", "ppi", false },
    [RT_DECIMAL_GET_INTEGER] = { "cob_decimal_get_integer", "l", "p", false },
    [RT_MOVE] = { "cob_move", "v", "pp", false },
    [RT_REPLICATE] = { "cob_replicate", "v", "pii", false },
    [RT_COMPARE] = { "cob_compare", "i", "pp", false },
    [RT_IS_NUMERIC] = { "cob_is_numeric", "i", "p", false },
    [RT_IS_ALPHABETIC] = { "cob_is_alphabetic", "i", "pi", false },
    [RT_IS_CLASS] = { "cob_is_class", "i", "pp", false },
    [RT_CONSOLE] = { "cob_console", "p", "i", false },
    [RT_DISPLAY] = { "cob_display", "v", "pp", false },
    [RT_DISPLAY_END] = { "cob_display_end", "v", "pi", false },
    [RT_ACCEPT] = { "cob_accept", "i", "p", false },
    [RT_ACCEPT_FROM] = { "cob_accept_from", "v", "pi", false },
    [RT_INSPECT_INIT] = { "cob_inspect_init", "v", "p", false },
    [RT_INSPECT_BEFORE] = { "cob_inspect_before", "v", "p", false },
    [RT_INSPECT_AFTER] = { "cob_inspect_after", "v", "p", false },
    [RT_INSPECT_TALLY_TARGET] = { "cob_inspect_tally_target", "v", "p", false },
    [RT_INSPECT_TALLY] = { "cob_inspect_tally", "v", "ip", false },
    [RT_INSPECT_REPLACE] = { "cob_inspect_replace", "v", "ipp", false },
    [RT_INSPECT_CONVERTING] = { "cob_inspect_converting", "v", "pp", false },
    [RT_INSPECT_FINISH] = { "cob_inspect_finish", "v", "", false },
    [RT_STRING_INIT] = { "cob_string_init", "v", "pp", false },
    [RT_STRING_DELIMITED] = { "cob_string_delimited", "v", "p", false },
    [RT_STRING_APPEND] = { "cob_string_append", "v", "p", false },
    [RT_STRING_FINISH] = { "cob_string_finish", "i", "", false },
    [RT_UNSTRING_INIT] = { "cob_unstring_init", "v", "pp", false },
    [RT_UNSTRING_DELIMITER] = { "cob_unstring_delimiter", "v", "pi", false },
    [RT_UNSTRING_INTO] = { "cob_unstring_into", "v", "ppp", false },
    [RT_UNSTRING_FINISH] = { "cob_unstring_finish", "i", "p", false },
    [RT_LOOKUP_PROGRAM] = { "cob_lookup_program", "i", "ppi", false },
    [RT_FUNCTION] = { "cob_function", "p", "iip", false },
    [RT_FUNCTION_RESERVE] = { "cob_function_reserve", "v", "i", false },
    [RT_OPEN] = { "cob_open", "i", "ppii", false },
    [RT_CLOSE] = { "cob_close", "i", "ppii", false },
    [RT_FILE_OPEN_MODE] = { "cob_file_open_mode", "i", "p", false },
    [RT_SCREEN_DRIVER] = { "cob_screen_driver", "v", "i", false },
    [RT_SCREEN_DISPLAY] = { "cob_screen_display", "v", "piii", false },
    [RT_SCREEN_ACCEPT] = { "cob_screen_accept", "i", "piiiipp", false },
    [RT_SCREEN_KEY] = { "cob_screen_key", "i", "i", false },
    [RT_SCREEN_STATUS] = { "cob_screen_status", "i", "", false },
    [RT_SCREEN_LINES] = { "cob_screen_lines", "i", "", false },
    [RT_SCREEN_COLUMNS] = { "cob_screen_columns", "i", "", false },
    [RT_READ] = { "cob_read", "i", "ppiii", false },
    [RT_WRITE] = { "cob_write", "i", "ppiiii", false },
    [RT_REWRITE] = { "cob_rewrite", "i", "ppii", false },
    [RT_DELETE] = { "cob_delete", "i", "ppi", false },
    [RT_START] = { "cob_start", "i", "ppiiii", false },
    [RT_SORT_INIT] = { "cob_sort_init", "i", "ppipp", false },
    [RT_SORT_USING] = { "cob_sort_using", "i", "ppp", false },
    [RT_SORT_RELEASE] = { "cob_sort_release", "i", "p", false },
    [RT_SORT_RETURN] = { "cob_sort_return", "i", "pi", false },
    [RT_SORT_GIVING] = { "cob_sort_giving", "i", "pipp", false },
    [RT_SORT_CLOSE] = { "cob_sort_close", "v", "p", false },
};

static anvil_func_t *declared[RT_COUNT];

static anvil_type_t *type_for(char code)
{
    switch (code) {
    case 'i':
        return cg.i32;
    case 'l':
        return cg.i64;
    case 'p':
        return cg.ptr;
    default:
        return cg.void_type;
    }
}

static anvil_func_t *declaration(runtime_function function)
{
    if (declared[function])
        return declared[function];
    const runtime_signature *signature = &signatures[function];
    anvil_type_t *params[8];
    size_t count = strlen(signature->params);
    for (size_t i = 0; i < count; i++)
        params[i] = type_for(signature->params[i]);
    anvil_type_t *type = anvil_type_func(cg.ctx, type_for(signature->result[0]), params, count, false);
    anvil_func_t *declared_function = anvil_func_declare(cg.module, signature->name, type);
    if (declared_function && signature->no_return) {
        anvil_func_set_noreturn(declared_function, true);
        anvil_func_set_cold(declared_function, true);
    }
    if (declared_function && signature->argument_effects &&
        (anvil_func_set_effects(declared_function, signature->argument_effects) != ANVIL_OK ||
         anvil_func_set_argument_memory_only(declared_function, true) != ANVIL_OK))
        fatal_error("internal error: cannot declare the effects of %s: %s", signature->name, anvil_ctx_get_error(cg.ctx));
    declared[function] = declared_function;
    return declared[function];
}

anvil_value_t *rt_call(runtime_function function, anvil_value_t **args, size_t count)
{
    const runtime_signature *signature = &signatures[function];
    if (count != strlen(signature->params))
        fatal_error("internal error: %s takes %zu arguments", signature->name, strlen(signature->params));
    for (size_t i = 0; i < count; i++)
        if (signature->params[i] == 'p')
            args[i] = cg_byte_pointer(args[i]);
    anvil_value_t *result = NULL;
    if (!anvil_build_call_checked(cg.ctx, anvil_func_get_value(declaration(function)), args, count,
                                  signature->result[0] == 'v' ? NULL : "rt", &result))
        fatal_error("internal error: cannot build a call to %s: %s", signature->name, anvil_ctx_get_error(cg.ctx));
    if (signature->no_return) {
        /* Every generated function returns an i32; this return is never reached. */
        anvil_build_ret(cg.ctx, cg_i32(0));
        cg_set_block(cg_block("after_no_return"));
    }
    return result;
}

void runtime_reset(void)
{
    memset(declared, 0, sizeof declared);
}
