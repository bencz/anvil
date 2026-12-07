/* The ANVIL module: target setup, functions and blocks, constants and the
 * storage of data items. */
#include "cobcy.h"

#include <anvil/anvil_debug.h>

#include <stdlib.h>
#include <string.h>

codegen cg;

bool codegen_init(void)
{
    cg.ctx = anvil_ctx_create_for_target(cobcy_options.arch);
    if (!cg.ctx) {
        fprintf(stderr, "cobcy: cannot create an ANVIL context for the target\n");
        return false;
    }
    if (cobcy_options.cpu) {
        anvil_cpu_model_t cpu;
        if (!anvil_cpu_model_lookup(cobcy_options.arch, cobcy_options.cpu, &cpu) || anvil_ctx_set_cpu(cg.ctx, cpu) != ANVIL_OK) {
            fprintf(stderr, "cobcy: unknown CPU model '%s' for the target\n", cobcy_options.cpu);
            return false;
        }
    }
    anvil_ctx_set_opt_level(cg.ctx, cobcy_options.opt_level);
    cg.module = anvil_module_create(cg.ctx, "cobol_program");
    cg.i32 = anvil_type_i32(cg.ctx);
    cg.i64 = anvil_type_i64(cg.ctx);
    cg.f64 = anvil_type_f64(cg.ctx);
    cg.byte = anvil_type_i8(cg.ctx);
    cg.pointer = anvil_type_ptr(cg.ctx, cg.byte);
    runtime_reset();

    anvil_type_t *main_type = anvil_type_func(cg.ctx, cg.i32, NULL, 0, false);
    anvil_func_t *main_function = anvil_func_create(cg.module, "main", main_type, ANVIL_LINK_EXTERNAL);
    if (!cg.module || !main_function)
        return false;
    cg_begin_function(main_function);
    return true;
}

void cg_begin_function(anvil_func_t *function)
{
    cg.function = function;
    cg.allocas = anvil_func_get_entry(function);
    cg.body = cg_block("start");
    cg_set_block(cg.body);
}

void cg_end_function(void)
{
    cg_set_block(cg.allocas);
    anvil_build_br(cg.ctx, cg.body);
    anvil_func_remove_unreachable_blocks(cg.function);
}

static bool write_output(const char *text, size_t length)
{
    FILE *out = fopen(cobcy_options.output, "wb");
    if (!out) {
        fprintf(stderr, "cobcy: cannot write '%s'\n", cobcy_options.output);
        return false;
    }
    bool ok = fwrite(text, 1, length, out) == length;
    ok = fclose(out) == 0 && ok;
    if (!ok)
        fprintf(stderr, "cobcy: cannot write '%s'\n", cobcy_options.output);
    return ok;
}

bool codegen_finish(void)
{
    if (!cg.ctx)
        return false;
    bool ok = !cob_error_occurred();
    if (ok) {
        char message[512];
        if (!anvil_module_verify(cg.module, message, sizeof message)) {
            fprintf(stderr, "cobcy: internal error, invalid IR: %s\n", message);
            ok = false;
        }
    }
    if (ok && cobcy_options.dump_ir)
        anvil_dump_module(stderr, cg.module);
    if (ok) {
        char *text = NULL;
        size_t length = 0;
        if (anvil_module_codegen(cg.module, &text, &length) != ANVIL_OK) {
            fprintf(stderr, "cobcy: code generation failed: %s\n", anvil_ctx_get_error(cg.ctx));
            ok = false;
        } else
            ok = write_output(text, length);
        free(text);
    }
    anvil_ctx_destroy(cg.ctx);
    memset(&cg, 0, sizeof cg);
    return ok;
}

anvil_block_t *cg_block(const char *name)
{
    return anvil_block_create(cg.function, name);
}

void cg_set_block(anvil_block_t *block)
{
    anvil_set_insert_point(cg.ctx, block);
}

void cg_branch(anvil_block_t *target)
{
    anvil_build_br(cg.ctx, target);
    cg_set_block(cg_block("unreachable"));
}

anvil_value_t *cg_alloca(anvil_type_t *type, const char *name)
{
    anvil_block_t *current = anvil_get_insert_block(cg.ctx);
    cg_set_block(cg.allocas);
    anvil_value_t *slot = anvil_build_alloca(cg.ctx, type, name);
    cg_set_block(current);
    return slot;
}

anvil_value_t *cg_i32(int32_t value)
{
    return anvil_const_i32(cg.ctx, value);
}

anvil_value_t *cg_i64(int64_t value)
{
    return anvil_const_i64(cg.ctx, value);
}

anvil_value_t *cg_f64(double value)
{
    return anvil_const_f64(cg.ctx, value);
}

anvil_value_t *cg_string(const char *text)
{
    return anvil_const_string(cg.ctx, text);
}

/* A global names its storage; as an operand it is its address constant. */
anvil_value_t *cg_byte_pointer(anvil_value_t *pointer)
{
    if (anvil_value_is_global(pointer))
        return anvil_const_ptr_cast(anvil_const_symbol_addr(pointer), cg.pointer);
    if (anvil_value_get_type(pointer) == cg.pointer)
        return pointer;
    return anvil_build_bitcast(cg.ctx, pointer, cg.pointer, "bytes");
}

anvil_value_t *data_address(const symbol *item)
{
    if (item->figurative == FIG_SPACE) {
        char spaces[SPACE_LENGTH + 1];
        memset(spaces, ' ', SPACE_LENGTH);
        spaces[SPACE_LENGTH] = '\0';
        return cg_string(spaces);
    }
    if (!item->parent)
        return item->global;
    return anvil_build_struct_gep(cg.ctx, item->parent->type, data_address(item->parent), item->field_index, "field");
}

anvil_value_t *cg_global(const char *name, anvil_type_t *type)
{
    return anvil_module_add_global(cg.module, name, type, ANVIL_LINK_INTERNAL);
}
