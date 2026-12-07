/* The run-time library's entry points as ANVIL declarations.  Each
 * signature mirrors its C prototype in coblib/cob.h: 'v' void, 'i'
 * int32_t, 'l' int64_t, 'd' double, 'p' any pointer. */
#include "cobcy.h"

#include <string.h>

typedef struct runtime_signature {
    const char *name;
    const char *result;
    const char *params;
} runtime_signature;

static const runtime_signature signatures[RT_COUNT] = {
    [RT_FINISH] = { "cob_finish", "v", "" },
    [RT_STOP_RUN] = { "cob_stop_run", "v", "" },
    [RT_CONSOLE] = { "cob_console", "p", "" },
    [RT_WRITE_TEXT] = { "cob_write_text", "v", "ppi" },
    [RT_WRITE_ALNUM] = { "cob_write_alnum", "v", "ppip" },
    [RT_WRITE_INT] = { "cob_write_int", "v", "plp" },
    [RT_WRITE_FLOAT] = { "cob_write_float", "v", "pdp" },
    [RT_READ_ALNUM] = { "cob_read_alnum", "v", "ppip" },
    [RT_READ_INT] = { "cob_read_int", "v", "ppp" },
    [RT_READ_FLOAT] = { "cob_read_float", "v", "ppp" },
    [RT_MOVE_ALNUM] = { "cob_move_alnum", "v", "pipi" },
    [RT_FIT_INT] = { "cob_fit_int", "l", "lii" },
    [RT_FIT_FLOAT] = { "cob_fit_float", "d", "diii" },
    [RT_FIT_FLOAT_INT] = { "cob_fit_float_int", "l", "dii" },
    [RT_ROUND] = { "cob_round", "d", "di" },
    [RT_ACCEPT_INT] = { "cob_accept_int", "v", "pp" },
    [RT_ACCEPT_FLOAT] = { "cob_accept_float", "v", "pp" },
    [RT_MOVE_INT_ALNUM] = { "cob_move_int_alnum", "v", "pilp" },
    [RT_MOVE_FLOAT_ALNUM] = { "cob_move_float_alnum", "v", "pidp" },
    [RT_ALNUM_TO_INT] = { "cob_alnum_to_int", "l", "pi" },
    [RT_ALNUM_TO_FLOAT] = { "cob_alnum_to_float", "d", "pi" },
    [RT_COMPARE_ALNUM] = { "cob_compare_alnum", "i", "pipi" },
    [RT_IS_ALPHABETIC] = { "cob_is_alphabetic", "i", "pii" },
    [RT_ACCEPT_DATE] = { "cob_accept_date", "l", "" },
    [RT_ACCEPT_DAY] = { "cob_accept_day", "l", "" },
    [RT_ACCEPT_TIME] = { "cob_accept_time", "l", "" },
    [RT_ACCEPT_WEEKDAY] = { "cob_accept_weekday", "l", "" },
    [RT_OPEN] = { "cob_open", "v", "ppi" },
    [RT_CLOSE] = { "cob_close", "v", "p" },
    [RT_SET_KEY_INT] = { "cob_set_key_int", "v", "plp" },
    [RT_SET_KEY_ALNUM] = { "cob_set_key_alnum", "v", "ppi" },
    [RT_WRITE_BEGIN] = { "cob_write_begin", "v", "p" },
    [RT_REWRITE_BEGIN] = { "cob_rewrite_begin", "v", "p" },
    [RT_WRITE_END] = { "cob_write_end", "v", "p" },
    [RT_READ_BEGIN] = { "cob_read_begin", "v", "p" },
    [RT_READ_END] = { "cob_read_end", "v", "p" },
    [RT_AT_END] = { "cob_at_end", "i", "p" },
};

static anvil_func_t *declared[RT_COUNT];
static anvil_type_t *file_desc_type;

static anvil_type_t *type_for(char code)
{
    switch (code) {
    case 'i':
        return cg.i32;
    case 'l':
        return cg.i64;
    case 'd':
        return cg.f64;
    case 'p':
        return cg.pointer;
    default:
        return anvil_type_void(cg.ctx);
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
    declared[function] = anvil_func_declare(cg.module, signature->name, type);
    return declared[function];
}

anvil_value_t *rt_call(runtime_function function, anvil_value_t **args, size_t count)
{
    const runtime_signature *signature = &signatures[function];
    for (size_t i = 0; i < count; i++)
        if (signature->params[i] == 'p')
            args[i] = cg_byte_pointer(args[i]);
    anvil_value_t *result = NULL;
    if (!anvil_build_call_checked(cg.ctx, anvil_func_get_value(declaration(function)), args, count,
                                  signature->result[0] == 'v' ? NULL : "rt", &result))
        cob_error("cannot build a call to %s: %s", signature->name, anvil_ctx_get_error(cg.ctx));
    return result;
}

/* cob_file_desc: four pointers, then the organization and access mode. */
anvil_type_t *rt_file_desc_type(void)
{
    if (!file_desc_type) {
        anvil_type_t *fields[] = { cg.pointer, cg.pointer, cg.pointer, cg.pointer, cg.i32, cg.i32 };
        file_desc_type = anvil_type_literal_struct(cg.ctx, fields, sizeof fields / sizeof fields[0], false);
    }
    return file_desc_type;
}

void runtime_reset(void)
{
    memset(declared, 0, sizeof declared);
    file_desc_type = NULL;
}
