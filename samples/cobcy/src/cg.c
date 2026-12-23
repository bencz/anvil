/* The ANVIL module: target setup, blocks, constants, temporaries and the
 * output. */
#include "codegen.h"

#include <anvil/anvil_debug.h>

#include <stdlib.h>
#include <string.h>

codegen cg;

typedef struct constant_entry {
    unsigned char *bytes;
    size_t length;
    bool writable;
    anvil_value_t *value;
} constant_entry;

typedef struct attr_entry {
    cob_attr attr;
    char *picture;
    anvil_value_t *value;
} attr_entry;

static vec constants;
static vec attrs;

static bool codegen_init(void)
{
    memset(&cg, 0, sizeof cg);
    anvil_error_t context_error;
    cg.ctx = anvil_ctx_create_for_target(cobcy_options.arch, &context_error);
    if (!cg.ctx) {
        fprintf(stderr, "cobcy: cannot create an ANVIL context for the target: %s\n", anvil_error_string(context_error));
        return false;
    }
    if (cobcy_options.abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(cg.ctx, cobcy_options.abi) != ANVIL_OK) {
        fprintf(stderr, "cobcy: the target does not take this ABI\n");
        return false;
    }
    if (cobcy_options.cpu && anvil_ctx_set_cpu_by_name(cg.ctx, cobcy_options.cpu) != ANVIL_OK) {
        fprintf(stderr, "cobcy: %s\n", anvil_ctx_get_error(cg.ctx));
        return false;
    }
    anvil_ctx_set_opt_level(cg.ctx, cobcy_options.opt_level);
    cg.module = anvil_module_create(cg.ctx, "cobol_program");
    if (!cg.module)
        return false;
    /* The C library's routines for the block memory operations ANVIL does not expand (the runtime links the C
     * library on every target that calls one). */
    static const struct {
        anvil_op_t operation;
        const char *name;
    } memory_routines[] = { { ANVIL_OP_MEM_COPY, "memcpy" }, { ANVIL_OP_MEM_MOVE, "memmove" }, { ANVIL_OP_MEM_FILL, "memset" },
                            { ANVIL_OP_MEM_COMPARE, "memcmp" } };
    for (size_t i = 0; i < sizeof memory_routines / sizeof memory_routines[0]; i++)
        if (!anvil_module_set_mem_routine(cg.module, memory_routines[i].operation, memory_routines[i].name))
            return false;
    /* The source is the unit's primary file, named as given. */
    if (cobcy_options.debug_info &&
        (!anvil_module_add_debug_file(cg.module, cobcy_options.source, NULL) || anvil_module_set_debug_language(cg.module, ANVIL_DEBUG_LANG_COBOL85) != ANVIL_OK ||
         anvil_module_set_debug_producer(cg.module, "cobcy") != ANVIL_OK)) {
        fprintf(stderr, "cobcy: cannot set up the debug information: %s\n", anvil_ctx_get_error(cg.ctx));
        return false;
    }
    const anvil_arch_info_t *info = anvil_ctx_get_arch_info(cg.ctx);
    cg.big_endian = info->endian == ANVIL_ENDIAN_BIG;
    cg.pointer_size = info->ptr_size;
    cg.i1 = anvil_type_i1(cg.ctx);
    cg.i8 = anvil_type_i8(cg.ctx);
    cg.i16 = anvil_type_i16(cg.ctx);
    cg.i32 = anvil_type_i32(cg.ctx);
    cg.i64 = anvil_type_i64(cg.ctx);
    cg.ptr = anvil_type_ptr(cg.ctx, cg.i8);
    cg.void_type = anvil_type_void(cg.ctx);
    anvil_type_t *field_members[] = { cg.ptr, cg.ptr, cg.i32 };
    cg.field_type = anvil_type_literal_struct(cg.ctx, field_members, 3, false);
    anvil_type_t *attr_members[] = { cg.i8, cg.i8, cg.i8, cg.i8, cg.i8, cg.ptr };
    cg.attr_type = anvil_type_literal_struct(cg.ctx, attr_members, 6, false);
    cg.decimal_type = anvil_type_array(cg.ctx, cg.i64, COB_DECIMAL_SIZE / 8);
    runtime_reset();
    constants.count = 0;
    attrs.count = 0;
    return true;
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

static bool codegen_finish(void)
{
    bool ok = !error_count();
    if (ok) {
        char message[1024];
        if (!anvil_module_verify(cg.module, message, sizeof message)) {
            fprintf(stderr, "cobcy: internal error, invalid IR: %s\n", message);
            if (cobcy_options.dump_ir)
                anvil_dump_module(stderr, cg.module);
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
    return ok;
}

bool codegen_program_set(vec *programs)
{
    if (!codegen_init())
        return false;
    bool ok = cg_programs(programs);
    return codegen_finish() && ok;
}

anvil_block_t *cg_block(const char *name)
{
    return anvil_block_create(cg.function, name);
}

unsigned cg_debug_file(location loc)
{
    if (!cobcy_options.debug_info || !loc.file)
        return 0;
    if (loc.file != cg.debug_name) {
        cg.debug_file = anvil_module_add_debug_file(cg.module, loc.file, NULL);
        cg.debug_name = loc.file;
        if (!cg.debug_file)
            fatal_error("cannot add %s to the debug information: %s", loc.file, anvil_ctx_get_error(cg.ctx));
    }
    return cg.debug_file;
}

void cg_debug_loc(location loc)
{
    if (cobcy_options.debug_info && loc.file)
        anvil_set_debug_loc(cg.ctx, cg_debug_file(loc), loc.line > 0 ? (unsigned)loc.line : 0, 0);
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

void cg_cond_branch(anvil_value_t *condition, anvil_block_t *yes, anvil_block_t *no)
{
    anvil_build_br_cond(cg.ctx, condition, yes, no);
}

anvil_value_t *cg_alloca(anvil_type_t *type, const char *name)
{
    anvil_block_t *current = anvil_get_insert_block(cg.ctx);
    cg_set_block(cg.allocas);
    anvil_value_t *slot = anvil_build_alloca(cg.ctx, type, name);
    cg_set_block(current);
    return slot;
}

/* Aligned to 8, so that native items placed there may be accessed whole. */
anvil_value_t *cg_alloca_bytes(int size, const char *name)
{
    anvil_type_t *type = anvil_type_array(cg.ctx, cg.i64, (size_t)(size + 7) / 8 ? (size_t)(size + 7) / 8 : 1);
    return cg_byte_pointer(cg_alloca(type, name));
}

anvil_value_t *cg_i32(int32_t value)
{
    return anvil_const_i32(cg.ctx, value);
}

anvil_value_t *cg_i64(int64_t value)
{
    return anvil_const_i64(cg.ctx, value);
}

anvil_value_t *cg_null(void)
{
    return anvil_const_null(cg.ctx, cg.ptr);
}

anvil_value_t *cg_byte_pointer(anvil_value_t *pointer)
{
    if (anvil_value_is_global(pointer))
        return anvil_const_ptr_cast(anvil_const_symbol_addr(pointer), cg.ptr);
    if (anvil_value_get_type(pointer) == cg.ptr)
        return pointer;
    return anvil_build_bitcast(cg.ctx, pointer, cg.ptr, "bytes");
}

anvil_value_t *cg_offset(anvil_value_t *base, anvil_value_t *offset)
{
    if (cg.pointer_size == 4 && anvil_value_get_type(offset) == cg.i64)
        offset = anvil_build_trunc(cg.ctx, offset, cg.i32, "offset");
    anvil_value_t *indices[] = { offset };
    return anvil_build_gep(cg.ctx, cg.i8, cg_byte_pointer(base), indices, 1, "at");
}

anvil_value_t *cg_offset_const(anvil_value_t *base, int64_t offset)
{
    if (!offset)
        return cg_byte_pointer(base);
    return cg_offset(base, cg.pointer_size == 4 ? cg_i32((int32_t)offset) : cg_i64(offset));
}

char *cg_symbol(const char *prefix)
{
    return xprintf("cobol_%s_%d", prefix, cg.unique++);
}

anvil_value_t *cg_bytes(const unsigned char *bytes, size_t length, bool writable)
{
    if (!writable)
        for (size_t i = 0; i < constants.count; i++) {
            constant_entry *e = VEC_AT(constants, i);
            if (!e->writable && e->length == length && memcmp(e->bytes, bytes, length) == 0)
                return e->value;
        }
    size_t count = length ? length : 1;
    anvil_type_t *type = anvil_type_array(cg.ctx, cg.i8, count);
    char *name = cg_symbol(writable ? "data" : "literal");
    anvil_value_t *global = anvil_module_add_global(cg.module, name, type, ANVIL_LINK_INTERNAL);
    free(name);
    bool all_zero = true;
    for (size_t i = 0; i < length; i++)
        all_zero &= bytes[i] == 0;
    if (all_zero)
        anvil_global_set_initializer(global, anvil_const_zero(cg.ctx, type));
    else {
        anvil_value_t **elements = xmalloc(count * sizeof *elements);
        for (size_t i = 0; i < count; i++)
            elements[i] = anvil_const_i8(cg.ctx, (int8_t)(i < length ? bytes[i] : 0));
        anvil_global_set_initializer(global, anvil_const_array(cg.ctx, cg.i8, elements, count));
        free(elements);
    }
    anvil_global_set_alignment(global, 8);
    if (!writable)
        anvil_global_set_constant(global, true);
    constant_entry *e = xcalloc(1, sizeof *e);
    e->bytes = xmalloc(count);
    memcpy(e->bytes, bytes, length);
    e->length = length;
    e->writable = writable;
    e->value = global;
    vec_push(&constants, e);
    return global;
}

anvil_value_t *cg_cstring(const char *text)
{
    return cg_bytes((const unsigned char *)text, strlen(text) + 1, false);
}

anvil_value_t *cg_attr(const cob_attr *attr)
{
    for (size_t i = 0; i < attrs.count; i++) {
        attr_entry *e = VEC_AT(attrs, i);
        if (e->attr.type == attr->type && e->attr.digits == attr->digits && e->attr.scale == attr->scale && e->attr.flags == attr->flags &&
            e->attr.currency == attr->currency && ((!e->picture && !attr->picture) || (e->picture && attr->picture && !strcmp(e->picture, attr->picture))))
            return e->value;
    }
    char *name = cg_symbol("attr");
    anvil_value_t *global = anvil_module_add_global(cg.module, name, cg.attr_type, ANVIL_LINK_INTERNAL);
    free(name);
    anvil_value_t *members[] = {
        anvil_const_i8(cg.ctx, (int8_t)attr->type),  anvil_const_i8(cg.ctx, (int8_t)attr->digits),
        anvil_const_i8(cg.ctx, (int8_t)attr->scale), anvil_const_i8(cg.ctx, (int8_t)attr->flags),
        anvil_const_i8(cg.ctx, (int8_t)attr->currency),
        attr->picture ? cg_byte_pointer(cg_cstring(attr->picture)) : cg_null(),
    };
    anvil_global_set_initializer(global, anvil_const_struct(cg.ctx, cg.attr_type, members, 6));
    anvil_global_set_constant(global, true);
    attr_entry *e = xcalloc(1, sizeof *e);
    e->attr = *attr;
    e->picture = attr->picture ? xstrdup(attr->picture) : NULL;
    e->value = global;
    vec_push(&attrs, e);
    return global;
}

/* `pointer` viewed as a pointer to `type`: memory is accessed through a
 * pointer of the accessed type. */
static anvil_value_t *pointer_to(anvil_value_t *pointer, anvil_type_t *type)
{
    anvil_type_t *want = anvil_type_ptr(cg.ctx, type);
    if (anvil_value_is_global(pointer))
        return anvil_const_ptr_cast(anvil_const_symbol_addr(pointer), want);
    if (anvil_value_get_type(pointer) == want)
        return pointer;
    return anvil_build_bitcast(cg.ctx, pointer, want, "typed");
}

anvil_value_t *cg_load(anvil_type_t *type, anvil_value_t *pointer, const char *name)
{
    return anvil_build_load(cg.ctx, type, pointer_to(pointer, type), name);
}

void cg_store(anvil_value_t *value, anvil_value_t *pointer)
{
    anvil_build_store(cg.ctx, value, pointer_to(pointer, anvil_value_get_type(value)));
}

anvil_value_t *cg_load_i32(anvil_value_t *pointer)
{
    return cg_load(cg.i32, pointer, "value");
}

anvil_value_t *cg_field_slot(void)
{
    if (cg.field_slots_used == cg.field_slots.count)
        vec_push(&cg.field_slots, cg_alloca(cg.field_type, "field"));
    return VEC_AT(cg.field_slots, cg.field_slots_used++);
}

anvil_value_t *cg_decimal_slot(void)
{
    if (cg.decimal_slots_used == cg.decimal_slots.count)
        vec_push(&cg.decimal_slots, cg_alloca(cg.decimal_type, "decimal"));
    return VEC_AT(cg.decimal_slots, cg.decimal_slots_used++);
}

void cg_statement_start(void)
{
    cg.field_slots_used = 0;
    cg.decimal_slots_used = 0;
    cg.function_results_used = 0;
}
