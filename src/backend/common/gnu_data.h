/* GNU assembler data emission shared by x86, PowerPC and AArch64.
 * Layout comes from the target's types; symbol spelling is supplied by callback.
 * This internal interface owns no calling convention or host-platform policy.
 */
#ifndef ANVIL_BACKEND_GNU_DATA_H
#define ANVIL_BACKEND_GNU_DATA_H

#include "anvil/anvil_internal.h"
#include "anvil/anvil_machine.h"
#include "obj_format.h"

typedef struct {
    const anvil_value_t *value;
    char label[48];
} anvil_gnu_string_entry_t;

typedef struct {
    anvil_gnu_string_entry_t *entries;
    size_t count;
    size_t capacity;
    const char *label_prefix;
} anvil_gnu_string_pool_t;

typedef bool (*anvil_gnu_format_symbol_fn)(char *buffer, size_t capacity, const anvil_value_t *symbol, const char *default_prefix, void *user);
/* Whether a target's assembler reads `name`, where a symbol may stand, as
 * something else (a register). */
typedef bool (*anvil_gnu_reserved_name_fn)(const char *name);
/* `prefix` (NULL: none) + `name` as an assembler operand: in double quotes
 * when `reserved` (NULL: no such names) takes the plain spelling.  False
 * when it does not fit `capacity` bytes. */
bool anvil_gnu_symbol_spelling(char *buffer, size_t capacity, const char *prefix, const char *name, anvil_gnu_reserved_name_fn reserved);

/* The data directive of an integer of `size` bytes (1, 2, 4 or 8); NULL
 * for another size. */
const char *anvil_gnu_size_directive(size_t size);

/* `value` (NULL: empty) in double quotes as GNU as reads it back byte for
 * byte: escapes for quotes, backslashes and unprintable bytes. */
void anvil_gnu_emit_quoted(anvil_strbuf_t *out, const char *value);

void anvil_gnu_string_pool_init(anvil_gnu_string_pool_t *pool, const char *label_prefix);
void anvil_gnu_string_pool_destroy(anvil_gnu_string_pool_t *pool);
/* Each string aligned to `min_alignment` bytes (0 or 1: packed), in the
 * format's string section for that alignment. */
bool anvil_gnu_string_pool_emit(anvil_strbuf_t *out, const anvil_gnu_string_pool_t *pool, const anvil_obj_format_t *format, size_t min_alignment);
/* A MIR function's string literals in the format's string section: each
 * label (aligned to `min_alignment`, as above), then its bytes
 * NUL-terminated and escaped for GNU as. */
bool anvil_gnu_emit_mir_strings(anvil_strbuf_t *out, const anvil_mir_func_t *mir, const anvil_obj_format_t *format, size_t min_alignment);
/* A function's literal pool: constants (FP values, vector masks) that its
 * code loads from memory, each entry 4, 8 or 16 bytes, numbered in the order
 * the code first asks for them (the printing order: deterministic).  A
 * 16-byte entry is two 8-byte words in address order. */
typedef struct {
    uint64_t words[2];
    uint8_t size;
} anvil_gnu_literal_t;

typedef struct {
    anvil_gnu_literal_t *entries;
    size_t count;
    size_t capacity;
    size_t *slots; /* open-addressed index of the entries: entry + 1, 0 when free */
    size_t slot_count; /* a power of two, at least twice count */
    anvil_strbuf_t label; /* the last label anvil_gnu_literal returned */
} anvil_gnu_literal_pool_t;

void anvil_gnu_literal_pool_destroy(anvil_gnu_literal_pool_t *pool);
/* The label of the entry holding `size` (4, 8 or 16) bytes of `low` and
 * `high` (a new entry when none holds them yet): the format's local-label
 * prefix, the function's name, `_lit` and the entry's index (no block label
 * or other printer label ends that way).  Valid until the next call; NULL
 * when memory runs out or the size is not 4, 8 or 16. */
const char *anvil_gnu_literal(anvil_gnu_literal_pool_t *pool, const anvil_obj_format_t *format, const char *function, uint64_t low, uint64_t high,
                              unsigned size);
/* The entries with their labels, aligned to their sizes, 16-byte ones
 * first, then 8 and 4, in the format's literal sections (mergeable on ELF
 * and Mach-O, so the linker keeps one copy of a value across functions). */
bool anvil_gnu_literal_pool_emit(anvil_strbuf_t *out, const anvil_gnu_literal_pool_t *pool, const anvil_obj_format_t *format, const char *function);

/* What a backend supplies to emit a module's global variables. */
typedef struct {
    const anvil_obj_format_t *format;
    const char *symbol_prefix;
    size_t pointer_size;
    anvil_gnu_format_symbol_fn format_symbol; /* NULL: prefix + name */
    void *format_user;
    anvil_gnu_reserved_name_fn reserved_name; /* names spelled in quotes (anvil_gnu_symbol_spelling) */
    /* The least alignment of every object, string literals included, for
     * a target whose address instructions reach only aligned data (0 or
     * 1: none). */
    size_t min_alignment;
} anvil_gnu_globals_config_t;

/* Every non-function global of `mod`: binding by linkage, uncapped
 * alignment, ELF `.type`/`.size`, zero-initialized objects in the
 * zero-fill section where the format has a plain one, then the pooled string
 * literals in the format's string section. */
bool anvil_gnu_emit_globals(anvil_strbuf_t *out, const anvil_module_t *mod, const anvil_gnu_globals_config_t *config);

#endif
