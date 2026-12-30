#include "../systemz_internal.h"

void systemz_uppercase(char *dest, const char *src, size_t max_len)
{
    size_t i = 0;
    if (!dest || max_len == 0)
        return;
    if (!src)
        src = "ANON";
    for (; i + 1 < max_len && src[i]; i++) {
        char c = src[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - ('a' - 'A'));
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            dest[i] = c;
        } else {
            dest[i] = '_';
        }
    }
    dest[i] = '\0';
}

/* Whether a lowercase name uppercases to a register equate (R0-R15,
 * F0-F15, V0-V31), which the module defines itself. */
static bool systemz_register_equate(const char *src, size_t length)
{
    int equated = src[0] == 'v' ? SYSTEMZ_VECTOR_REGS : SYSTEMZ_HLASM_EQUATED_REGISTERS;
    if (length < 2 || (src[0] != 'r' && src[0] != 'f' && src[0] != 'v') || (src[1] == '0' && length > 2))
        return false;
    int number = 0;
    for (size_t i = 1; i < length; i++) {
        if (src[i] < '0' || src[i] > '9' || number >= equated)
            return false;
        number = number * 10 + (src[i] - '0');
    }
    return number < equated;
}

/* A lowercase C-style name of at most 8 characters, which uppercases to a
 * valid ordinary symbol no other mapped name can produce. */
static bool systemz_plain_name(const char *src, size_t length)
{
    if (length == 0 || length > 8 || (src[0] >= '0' && src[0] <= '9') || systemz_register_equate(src, length))
        return false;
    for (size_t i = 0; i < length; i++) {
        char c = src[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    }
    return true;
}

/* Every source symbol maps to one HLASM name, the same in every module:
 * plain names uppercase, any other name (mixed case, other characters,
 * longer than an OBJ external's 8 characters, a register equate's) keeps up to three leading
 * characters and gets '@' and a hash of the full name. '@' never occurs in
 * a plain name, and internal labels use '#', so the classes cannot
 * collide. */
bool systemz_symbol_name(char *dest, size_t max_len, const char *src)
{
    if (!dest || max_len < 9)
        return false;
    if (!src || !src[0])
        src = "anon";
    size_t length = strlen(src);
    if (systemz_plain_name(src, length)) {
        systemz_uppercase(dest, src, max_len);
        return length < max_len;
    }

    uint64_t hash = anvil_hash_bytes(src, length);

    static const char digits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUV";
    size_t out = 0;
    for (size_t i = 0; i < length && out < 3; i++) {
        char c = src[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - ('a' - 'A'));
        bool letter = c >= 'A' && c <= 'Z';
        if (letter || (out > 0 && ((c >= '0' && c <= '9') || c == '_')))
            dest[out++] = c;
        else if (out == 0)
            break;
    }
    dest[out++] = '@';
    while (out < 8) {
        dest[out++] = digits[hash & 31];
        hash >>= 5;
    }
    dest[out] = '\0';
    return true;
}

bool systemz_symbol_is_renamed(const char *src)
{
    return !src || !systemz_plain_name(src, strlen(src));
}

/* Whether the binder can know `src` by its source spelling: a C'' constant
 * holds characters of the source code page, not quotes or ampersands (which
 * the constant would need doubled), nor the bytes of a UTF-8 character,
 * which no EBCDIC code page spells. */
static bool systemz_alias_spellable(const char *src)
{
    for (const unsigned char *c = (const unsigned char *)src; *c; c++) {
        if (*c == '\'' || *c == '&' || *c >= 0x80)
            return false;
    }
    return true;
}

/* `ENTRY`/`EXTRN` for a source symbol; a renamed symbol also gets an ALIAS
 * so the binder resolves it by its source spelling, where one can carry it
 * (otherwise its HLASM name alone links it, between ANVIL's modules). */
void systemz_emit_external(anvil_strbuf_t *out, const char *directive, const char *src)
{
    char name[16];
    systemz_symbol_name(name, sizeof(name), src);
    anvil_strbuf_appendf(out, "         %-5s %s\n", directive, name);
    if (!src || !systemz_symbol_is_renamed(src) || !systemz_alias_spellable(src))
        return;

    /* Statements end in column 71; a longer one continues with a mark in
     * column 72 and resumes in column 16. */
    char line[512];
    int length = snprintf(line, sizeof(line), "%-8s ALIAS C'%s'", name, src);
    if (length < 0 || (size_t)length >= sizeof(line))
        return;
    size_t done = (size_t)length <= 71 ? (size_t)length : 71;
    anvil_strbuf_appendf(out, "%.*s%s\n", (int)done, line, (size_t)length > done ? "X" : "");
    while (done < (size_t)length) {
        size_t chunk = (size_t)length - done > 56 ? 56 : (size_t)length - done;
        anvil_strbuf_appendf(out, "               %.*s%s\n", (int)chunk, line + done, done + chunk < (size_t)length ? "X" : "");
        done += chunk;
    }
}

/* HLASM's spelling with '@' for '_', which Assembler XF lacks: a plain
 * name reads as GCCMVS spells it (PDPCLIB's PRINTF, @@CRT0). */
bool systemz_xf_symbol_name(char *dest, size_t max_len, const char *src)
{
    if (!systemz_symbol_name(dest, max_len, src))
        return false;
    for (char *c = dest; *c; c++)
        if (*c == '_')
            *c = '@';
    return true;
}

/* A statement ends in column 71; a remark starts in column 31 and stops
 * there. */
enum { SYSTEMZ_REMARK_COLUMN = 31, SYSTEMZ_LAST_COLUMN = 71 };

void systemz_hlasm_remark(anvil_strbuf_t *out, size_t start, const char *remark)
{
    size_t column = out->len - start;
    if (remark && column + 1 < SYSTEMZ_LAST_COLUMN) {
        size_t at = column < SYSTEMZ_REMARK_COLUMN - 1 ? SYSTEMZ_REMARK_COLUMN - 1 : column + 1;
        anvil_strbuf_appendf(out, "%*s%.*s", (int)(at - column), "", (int)(SYSTEMZ_LAST_COLUMN - at), remark);
    }
    anvil_strbuf_append(out, "\n");
}

/* Without ALIAS, a renamed symbol's source name is a remark beside it. */
void systemz_xf_emit_external(anvil_strbuf_t *out, const char *directive, const char *src)
{
    char name[SYSTEMZ_SHORT_SYMBOL + 1];
    systemz_xf_symbol_name(name, sizeof(name), src);
    size_t start = out->len;
    anvil_strbuf_appendf(out, "         %-5s %s", directive, name);
    systemz_hlasm_remark(out, start, src && (systemz_symbol_is_renamed(src) || strchr(src, '_')) ? src : NULL);
}

typedef struct {
    char name[SYSTEMZ_SHORT_SYMBOL + 1];
    const char *source;
} systemz_xf_spelling_t;

static int systemz_xf_spelling_order(const void *a, const void *b)
{
    const systemz_xf_spelling_t *left = a, *right = b;
    int order = strcmp(left->name, right->name);
    return order ? order : strcmp(left->source, right->source);
}

/* The module's name, functions and globals spelled and sorted: two
 * neighbours alike under different source names collide. */
bool systemz_xf_names_distinct(anvil_module_t *mod)
{
    size_t count = 1;
    for (const anvil_func_t *func = mod->funcs; func; func = func->next)
        count++;
    for (const anvil_global_t *g = mod->globals; g; g = g->next)
        count++;
    systemz_xf_spelling_t *names = malloc(count * sizeof(*names));
    if (!names) {
        anvil_set_error(mod->ctx, ANVIL_ERR_NOMEM, "out of memory checking the module's Assembler XF names");
        return false;
    }
    size_t n = 0;
    names[n++].source = mod->name && mod->name[0] ? mod->name : "anvil";
    for (const anvil_func_t *func = mod->funcs; func; func = func->next)
        names[n++].source = func->name ? func->name : "";
    for (const anvil_global_t *g = mod->globals; g; g = g->next)
        names[n++].source = g->value && g->value->name ? g->value->name : "";
    for (size_t i = 0; i < n; i++)
        systemz_xf_symbol_name(names[i].name, sizeof(names[i].name), names[i].source);
    qsort(names, n, sizeof(*names), systemz_xf_spelling_order);
    bool distinct = true;
    for (size_t i = 1; i < n && distinct; i++) {
        if (strcmp(names[i - 1].name, names[i].name) == 0 && strcmp(names[i - 1].source, names[i].source) != 0) {
            anvil_set_error(mod->ctx, ANVIL_ERR_CODEGEN, "symbols '%s' and '%s' both spell %s in Assembler XF's 8 characters", names[i - 1].source,
                            names[i].source, names[i].name);
            distinct = false;
        }
    }
    free(names);
    return distinct;
}
