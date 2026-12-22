#include "gnu_data.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void anvil_gnu_string_pool_init(anvil_gnu_string_pool_t *pool, const char *label_prefix)
{
    if (!pool)
        return;
    memset(pool, 0, sizeof(*pool));
    pool->label_prefix = label_prefix;
}

void anvil_gnu_string_pool_destroy(anvil_gnu_string_pool_t *pool)
{
    if (!pool)
        return;
    free(pool->entries);
    memset(pool, 0, sizeof(*pool));
}

static const char *anvil_gnu_string_pool_intern(anvil_gnu_string_pool_t *pool, const anvil_value_t *value)
{
    if (!pool || !pool->label_prefix || !value || value->kind != ANVIL_VAL_CONST_STRING || !value->data.str)
        return NULL;
    for (size_t i = 0; i < pool->count; i++)
        if (pool->entries[i].value == value)
            return pool->entries[i].label;
    if (pool->count == pool->capacity) {
        size_t capacity = pool->capacity ? pool->capacity * 2 : 8;
        if (capacity < pool->capacity || capacity > SIZE_MAX / sizeof(*pool->entries))
            return NULL;
        anvil_gnu_string_entry_t *entries = realloc(pool->entries, capacity * sizeof(*entries));
        if (!entries)
            return NULL;
        pool->entries = entries;
        pool->capacity = capacity;
    }
    anvil_gnu_string_entry_t *entry = &pool->entries[pool->count];
    entry->value = value;
    int length = snprintf(entry->label, sizeof(entry->label), "%s%zu", pool->label_prefix, pool->count);
    if (length < 0 || (size_t)length >= sizeof(entry->label))
        return NULL;
    pool->count++;
    return entry->label;
}

/* `label`, then the NUL-terminated string `value` as GNU as reads it back
 * byte for byte (escapes for quotes, backslashes and unprintable bytes). */
static void emit_asciz(anvil_strbuf_t *out, const char *label, const char *value)
{
    anvil_strbuf_appendf(out, "%s:\n\t.asciz \"", label);
    for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p; p++) {
        switch (*p) {
        case '\n':
            anvil_strbuf_append(out, "\\n");
            break;
        case '\r':
            anvil_strbuf_append(out, "\\r");
            break;
        case '\t':
            anvil_strbuf_append(out, "\\t");
            break;
        case '\\':
            anvil_strbuf_append(out, "\\\\");
            break;
        case '"':
            anvil_strbuf_append(out, "\\\"");
            break;
        default:
            if (*p < 0x20 || *p >= 0x7f)
                anvil_strbuf_appendf(out, "\\%03o", *p);
            else
                anvil_strbuf_append_char(out, (char)*p);
            break;
        }
    }
    anvil_strbuf_append(out, "\"\n");
}

bool anvil_gnu_string_pool_emit(anvil_strbuf_t *out, const anvil_gnu_string_pool_t *pool, const char *section)
{
    if (!out || !pool)
        return false;
    if (pool->count == 0)
        return true;
    if (section && section[0])
        anvil_strbuf_appendf(out, "%s\n", section);
    for (size_t i = 0; i < pool->count; i++)
        emit_asciz(out, pool->entries[i].label, pool->entries[i].value->data.str);
    return !out->failed;
}

bool anvil_gnu_emit_mir_strings(anvil_strbuf_t *out, const anvil_mir_func_t *mir, const anvil_obj_format_t *format)
{
    size_t count = anvil_mir_num_string_literals(mir);
    if (count > 0)
        anvil_strbuf_append(out, format->cstring_section);
    for (size_t i = 0; i < count; i++) {
        anvil_mir_string_literal_info_t info;
        if (!anvil_mir_get_string_literal_info(mir, i, &info) || !info.label)
            return false;
        emit_asciz(out, info.label, info.value);
    }
    return !out->failed;
}

static bool anvil_gnu_emit_integer(anvil_strbuf_t *out, size_t size, uint64_t bits);

void anvil_gnu_literal_pool_destroy(anvil_gnu_literal_pool_t *pool)
{
    if (!pool)
        return;
    free(pool->entries);
    free(pool->slots);
    anvil_strbuf_destroy(&pool->label);
    memset(pool, 0, sizeof(*pool));
}

static void literal_label(anvil_strbuf_t *out, const anvil_obj_format_t *format, const char *function, size_t index)
{
    anvil_strbuf_appendf(out, "%s%s_lit%zu", format->local_label_prefix, function, index);
}

/* The first slot to probe for an entry (slot_count a power of two). */
static size_t literal_slot(const anvil_gnu_literal_t *entry, size_t slot_count)
{
    uint64_t mixed = (entry->words[0] ^ entry->words[1] * UINT64_C(0x9E3779B97F4A7C15) ^ entry->size) * UINT64_C(0xC2B2AE3D27D4EB4F);
    return (size_t)(mixed ^ mixed >> 32) & (slot_count - 1);
}

static bool literal_equal(const anvil_gnu_literal_t *a, const anvil_gnu_literal_t *b)
{
    return a->size == b->size && a->words[0] == b->words[0] && a->words[1] == b->words[1];
}

/* The index's slot holding `entry`, or the free one where it would go. */
static size_t literal_find(const anvil_gnu_literal_pool_t *pool, const anvil_gnu_literal_t *entry)
{
    size_t slot = literal_slot(entry, pool->slot_count);
    while (pool->slots[slot] && !literal_equal(&pool->entries[pool->slots[slot] - 1], entry))
        slot = (slot + 1) & (pool->slot_count - 1);
    return slot;
}

/* Room in the index for one more entry, rebuilt at twice the size when it
 * would be over half full. */
static bool literal_index_reserve(anvil_gnu_literal_pool_t *pool)
{
    if (pool->slot_count && (pool->count + 1) <= pool->slot_count / 2)
        return true;
    size_t slot_count = pool->slot_count ? pool->slot_count * 2 : 16;
    if (slot_count > SIZE_MAX / sizeof(*pool->slots))
        return false;
    size_t *slots = calloc(slot_count, sizeof(*slots));
    if (!slots)
        return false;
    free(pool->slots);
    pool->slots = slots;
    pool->slot_count = slot_count;
    for (size_t i = 0; i < pool->count; i++)
        pool->slots[literal_find(pool, &pool->entries[i])] = i + 1;
    return true;
}

static long literal_pool_add(anvil_gnu_literal_pool_t *pool, uint64_t low, uint64_t high, unsigned size)
{
    if (!pool || (size != 4 && size != 8 && size != 16))
        return -1;
    if (size <= 8) {
        low &= anvil_opt_width_mask(size * 8);
        high = 0;
    }
    anvil_gnu_literal_t entry = {{low, high}, (uint8_t)size};
    if (!literal_index_reserve(pool))
        return -1;
    size_t slot = literal_find(pool, &entry);
    if (pool->slots[slot])
        return (long)(pool->slots[slot] - 1);
    if (pool->count == pool->capacity) {
        size_t capacity = pool->capacity ? pool->capacity * 2 : 8;
        if (capacity > SIZE_MAX / sizeof(*pool->entries) || capacity > (size_t)LONG_MAX)
            return -1;
        anvil_gnu_literal_t *entries = realloc(pool->entries, capacity * sizeof(*entries));
        if (!entries)
            return -1;
        pool->entries = entries;
        pool->capacity = capacity;
    }
    pool->entries[pool->count] = entry;
    pool->slots[slot] = pool->count + 1;
    return (long)pool->count++;
}

const char *anvil_gnu_literal(anvil_gnu_literal_pool_t *pool, const anvil_obj_format_t *format, const char *function, uint64_t low, uint64_t high,
                              unsigned size)
{
    long entry = format && function ? literal_pool_add(pool, low, high, size) : -1;
    if (entry < 0)
        return NULL;
    pool->label.len = 0;
    literal_label(&pool->label, format, function, (size_t)entry);
    return pool->label.failed || !pool->label.data ? NULL : pool->label.data;
}

bool anvil_gnu_literal_pool_emit(anvil_strbuf_t *out, const anvil_gnu_literal_pool_t *pool, const anvil_obj_format_t *format, const char *function)
{
    static const unsigned sizes[] = {16, 8, 4};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        bool started = false;
        for (size_t i = 0; i < pool->count; i++) {
            const anvil_gnu_literal_t *entry = &pool->entries[i];
            if (entry->size != sizes[s])
                continue;
            if (!started) {
                anvil_strbuf_append(out, sizes[s] == 16 ? format->literal16_section : sizes[s] == 8 ? format->literal8_section : format->literal4_section);
                anvil_obj_emit_align(out, sizes[s]);
            }
            started = true;
            literal_label(out, format, function, i);
            anvil_strbuf_append(out, ":\n");
            if (!anvil_gnu_emit_integer(out, sizes[s] == 4 ? 4 : 8, entry->words[0]) || (sizes[s] == 16 && !anvil_gnu_emit_integer(out, 8, entry->words[1])))
                return false;
        }
    }
    return !out->failed;
}

static bool anvil_gnu_emit_zero(anvil_strbuf_t *out, size_t size)
{
    if (!out || size == 0)
        return out != NULL;
    anvil_strbuf_appendf(out, "\t.zero %zu\n", size);
    return !out->failed;
}

static bool anvil_gnu_emit_integer(anvil_strbuf_t *out, size_t size, uint64_t bits)
{
    const char *directive;
    switch (size) {
    case 1:
        directive = ".byte";
        break;
    case 2:
        directive = ".short";
        break;
    case 4:
        directive = ".long";
        break;
    case 8:
        directive = ".quad";
        break;
    default:
        return false;
    }
    bits &= anvil_opt_width_mask((unsigned)size * 8);
    anvil_strbuf_appendf(out, "\t%s 0x%" PRIx64 "\n", directive, bits);
    return !out->failed;
}

bool anvil_gnu_symbol_spelling(char *buffer, size_t capacity, const char *prefix, const char *name, anvil_gnu_reserved_name_fn reserved)
{
    if (!buffer || !name)
        return false;
    int length = snprintf(buffer, capacity, "%s%s", prefix ? prefix : "", name);
    if (length < 0 || (size_t)length >= capacity)
        return false;
    if (!reserved || !reserved(buffer))
        return true;
    if ((size_t)length + 2 >= capacity)
        return false;
    memmove(buffer + 1, buffer, (size_t)length);
    buffer[0] = '"';
    buffer[length + 1] = '"';
    buffer[length + 2] = '\0';
    return true;
}

static bool anvil_gnu_emit_reloc(anvil_strbuf_t *out, const anvil_value_t *value, const anvil_gnu_globals_config_t *config)
{
    size_t pointer_size = config->pointer_size;
    if (!value || !value->type || value->type->kind != ANVIL_TYPE_PTR || (pointer_size != 4 && pointer_size != 8) || !value->data.reloc.symbol || !value->data.reloc.symbol->name) {
        return false;
    }
    const char *directive = pointer_size == 4 ? ".long" : ".quad";
    int64_t addend = value->data.reloc.addend;
    char formatted[320];
    if (config->format_symbol) {
        if (!config->format_symbol(formatted, sizeof(formatted), value->data.reloc.symbol, config->symbol_prefix, config->format_user))
            return false;
    } else if (!anvil_gnu_symbol_spelling(formatted, sizeof(formatted), config->symbol_prefix, value->data.reloc.symbol->name, config->reserved_name)) {
        return false;
    }
    anvil_strbuf_appendf(out, "\t%s %s", directive, formatted);
    if (addend > 0) {
        anvil_strbuf_appendf(out, "+%" PRId64, addend);
    } else if (addend < 0) {
        /* Printing -(INT64_MIN) would overflow.  Convert its magnitude in
           unsigned arithmetic instead. */
        uint64_t magnitude = UINT64_C(0) - (uint64_t)addend;
        anvil_strbuf_appendf(out, "-%" PRIu64, magnitude);
    }
    anvil_strbuf_append(out, "\n");
    return !out->failed;
}

static bool anvil_gnu_emit_constant(anvil_strbuf_t *out, const anvil_type_t *type, const anvil_value_t *value, const anvil_gnu_globals_config_t *config,
                                    anvil_gnu_string_pool_t *strings)
{
    if (!out || !type || type->size == 0 || !config)
        return false;
    size_t pointer_size = config->pointer_size;
    if (!value)
        return anvil_gnu_emit_zero(out, type->size);
    if (!value->type || !anvil_types_equal(type, value->type))
        return false;

    switch (value->kind) {
    case ANVIL_VAL_CONST_INT:
        return anvil_gnu_emit_integer(out, type->size, type->is_signed ? (uint64_t)value->data.i : value->data.u);
    case ANVIL_VAL_CONST_FLOAT: {
        if (type->kind == ANVIL_TYPE_F32 && type->size == 4) {
            float f = (float)value->data.f;
            uint32_t bits;
            memcpy(&bits, &f, sizeof(bits));
            return anvil_gnu_emit_integer(out, 4, bits);
        }
        if (type->kind == ANVIL_TYPE_F64 && type->size == 8) {
            uint64_t bits;
            memcpy(&bits, &value->data.f, sizeof(bits));
            return anvil_gnu_emit_integer(out, 8, bits);
        }
        return false;
    }
    case ANVIL_VAL_CONST_NULL:
        return type->kind == ANVIL_TYPE_PTR && type->size == pointer_size && anvil_gnu_emit_zero(out, pointer_size);
    case ANVIL_VAL_CONST_ZERO:
        return anvil_gnu_emit_zero(out, type->size);
    case ANVIL_VAL_CONST_SYMBOL_ADDR:
    case ANVIL_VAL_CONST_GEP:
        return type->size == pointer_size && anvil_gnu_emit_reloc(out, value, config);
    case ANVIL_VAL_CONST_STRING: {
        if (type->kind != ANVIL_TYPE_PTR || type->size != pointer_size)
            return false;
        const char *label = anvil_gnu_string_pool_intern(strings, value);
        if (!label)
            return false;
        anvil_strbuf_appendf(out, "\t%s %s\n", pointer_size == 4 ? ".long" : ".quad", label);
        return !out->failed;
    }
    case ANVIL_VAL_CONST_ARRAY:
        if (type->kind != ANVIL_TYPE_ARRAY || value->data.aggregate.num_elements != type->data.array.count) {
            return false;
        }
        for (size_t i = 0; i < type->data.array.count; i++) {
            if (!anvil_gnu_emit_constant(out, type->data.array.elem, value->data.aggregate.elements[i], config, strings))
                return false;
        }
        return true;
    case ANVIL_VAL_CONST_STRUCT: {
        if (type->kind == ANVIL_TYPE_STRUCT && type->data.struc.complete && type->data.struc.is_union) {
            /* The chosen member at offset 0, then zeros. */
            size_t member = value->data.aggregate.union_member;
            if (value->data.aggregate.num_elements != 1 || member >= type->data.struc.num_fields)
                return false;
            const anvil_type_t *member_type = type->data.struc.fields[member];
            return member_type->size <= type->size &&
                   anvil_gnu_emit_constant(out, member_type, value->data.aggregate.elements[0], config, strings) &&
                   anvil_gnu_emit_zero(out, type->size - member_type->size);
        }
        if (type->kind != ANVIL_TYPE_STRUCT || !type->data.struc.complete || value->data.aggregate.num_elements != type->data.struc.num_fields)
            return false;
        size_t cursor = 0;
        for (size_t i = 0; i < type->data.struc.num_fields; i++) {
            size_t offset = type->data.struc.offsets[i];
            const anvil_type_t *field_type = type->data.struc.fields[i];
            if (!field_type || offset < cursor || field_type->size > type->size - offset)
                return false;
            /* A member without bytes (an empty array) gives none. */
            if (!anvil_gnu_emit_zero(out, offset - cursor) ||
                (field_type->size > 0 &&
                 !anvil_gnu_emit_constant(out, field_type, value->data.aggregate.elements[i], config, strings)))
                return false;
            cursor = offset + field_type->size;
        }
        return cursor <= type->size && anvil_gnu_emit_zero(out, type->size - cursor);
    }
    case ANVIL_VAL_CONST_DECIMAL: {
        if (type->kind != ANVIL_TYPE_DECIMAL)
            return false;
        unsigned char *bytes = malloc(type->size);
        bool ok = bytes && anvil_decimal_constant_bytes(type, value->data.decimal, bytes);
        for (size_t i = 0; ok && i < type->size; i++)
            ok = anvil_gnu_emit_integer(out, 1, bytes[i]);
        free(bytes);
        return ok;
    }
    case ANVIL_VAL_GLOBAL:
    case ANVIL_VAL_FUNC:
    case ANVIL_VAL_PARAM:
    case ANVIL_VAL_INSTR:
    case ANVIL_VAL_BLOCK:
        return false;
    }
    return false;
}

/* Whether a constant's image holds addresses the loader must relocate. */
static bool gnu_constant_needs_relocation(const anvil_value_t *value)
{
    if (!value)
        return false;
    switch (value->kind) {
    case ANVIL_VAL_CONST_SYMBOL_ADDR:
    case ANVIL_VAL_CONST_GEP:
        return true;
    case ANVIL_VAL_CONST_STRING:
        return value->type && value->type->kind == ANVIL_TYPE_PTR;
    case ANVIL_VAL_CONST_ARRAY:
    case ANVIL_VAL_CONST_STRUCT:
        for (size_t i = 0; i < value->data.aggregate.num_elements; i++)
            if (gnu_constant_needs_relocation(value->data.aggregate.elements[i]))
                return true;
        return false;
    default:
        return false;
    }
}

bool anvil_gnu_emit_globals(anvil_strbuf_t *out, const anvil_module_t *mod, const anvil_gnu_globals_config_t *config)
{
    if (!out || !mod || !config || !config->format)
        return false;
    const anvil_obj_format_t *format = config->format;
    anvil_gnu_string_pool_t strings;
    anvil_gnu_string_pool_init(&strings, ".Lanvil_global_string_");

    const char *section = NULL;
    bool ok = true;
    for (const anvil_global_t *g = mod->globals; ok && g; g = g->next) {
        const anvil_value_t *global = g->value;
        if (!global || (global->type && global->type->kind == ANVIL_TYPE_FUNC))
            continue;
        if (!global->name || !global->type) {
            ok = false;
            break;
        }
        char symbol[512];
        if (!anvil_gnu_symbol_spelling(symbol, sizeof(symbol), config->symbol_prefix, global->name, config->reserved_name)) {
            ok = false;
            break;
        }
        if (global->data.global.is_declaration) {
            anvil_strbuf_appendf(out, "\t.extern %s\n", symbol);
            continue;
        }
        size_t align = anvil_global_alignment(global);
        if (align > format->max_alignment) {
            anvil_set_error(global->owner_ctx, ANVIL_ERR_INVALID_TYPE, "Global '%s' aligned to %zu bytes exceeds the %s format's alignment (%zu)", global->name,
                            align, format->name, format->max_alignment);
            ok = false;
            break;
        }
        /* COMMON: an uninitialized tentative definition the linker merges. */
        if (global->data.global.linkage == ANVIL_LINK_COMMON && !global->data.global.init && !global->data.global.is_constant) {
            unsigned log2 = 0;
            while (((size_t)1 << log2) < align)
                log2++;
            anvil_strbuf_appendf(out, "\t.comm %s, %zu, %zu\n", symbol, global->type->size, format->comm_align_log2 ? (size_t)log2 : align);
            continue;
        }
        const char *wanted = global->data.global.is_constant
                                 ? (gnu_constant_needs_relocation(global->data.global.init) ? format->relro_section : format->rodata_section)
                                 : ((!global->data.global.init || global->data.global.init->kind == ANVIL_VAL_CONST_ZERO) && format->plain_bss
                                        ? format->bss_section
                                        : format->data_section);
        if (section != wanted) {
            anvil_strbuf_append(out, wanted);
            section = wanted;
        }
        anvil_obj_emit_binding(out, format, global->data.global.linkage, symbol);
        anvil_obj_emit_align(out, align);
        if (format->symbol_type_size)
            anvil_strbuf_appendf(out, "\t.type %s, %%object\n", symbol);
        anvil_strbuf_appendf(out, "%s:\n", symbol);
        ok = anvil_gnu_emit_constant(out, global->type, global->data.global.init, config, &strings);
        if (ok && format->symbol_type_size)
            anvil_strbuf_appendf(out, "\t.size %s, %zu\n", symbol, global->type->size);
    }
    if (ok && section)
        anvil_strbuf_append(out, "\n");
    if (ok) {
        char string_section[160];
        snprintf(string_section, sizeof(string_section), "%s", format->cstring_section);
        size_t length = strlen(string_section);
        if (length && string_section[length - 1] == '\n')
            string_section[length - 1] = '\0';
        ok = anvil_gnu_string_pool_emit(out, &strings, string_section);
    }
    anvil_gnu_string_pool_destroy(&strings);
    return ok && !out->failed;
}
