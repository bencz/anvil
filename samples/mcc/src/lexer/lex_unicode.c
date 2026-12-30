/*
 * MCC - Micro C Compiler
 * Lexer - UTF-8 decoding, identifier characters, NFC and homoglyph lookups
 */

#include "lex_unicode.h"

#include <stdlib.h>

/* Hangul syllable arithmetic (Unicode 3.12). */
#define HANGUL_S_BASE  0xAC00u
#define HANGUL_L_BASE  0x1100u
#define HANGUL_V_BASE  0x1161u
#define HANGUL_T_BASE  0x11A7u
#define HANGUL_L_COUNT 19u
#define HANGUL_V_COUNT 21u
#define HANGUL_T_COUNT 28u
#define HANGUL_N_COUNT (HANGUL_V_COUNT * HANGUL_T_COUNT)
#define HANGUL_S_COUNT (HANGUL_L_COUNT * HANGUL_N_COUNT)

/* The longest canonical decomposition of one character, in code points. */
#define UNICODE_DECOMPOSITION_MAX 4

lex_utf8_status_t lex_utf8_decode(const char *s, size_t available, uint32_t *point, size_t *length)
{
    const unsigned char *bytes = (const unsigned char *)s;
    *point = 0;
    *length = 1;
    if (available == 0)
        return LEX_UTF8_TRUNCATED;
    unsigned lead = bytes[0];
    if (lead < 0x80) {
        *point = lead;
        return LEX_UTF8_OK;
    }
    if (lex_utf8_continuation((int)lead))
        return LEX_UTF8_STRAY;
    if (lead >= 0xF8)
        return LEX_UTF8_INVALID_BYTE;
    size_t need = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    size_t have = 1;
    while (have < need && have < available && lex_utf8_continuation(bytes[have]))
        have++;
    *length = have;
    if (lead == 0xC0 || lead == 0xC1)
        return LEX_UTF8_OVERLONG;
    if (lead >= 0xF5)
        return LEX_UTF8_TOO_LARGE;
    /* Unicode 3.9, Table 3-7: the second byte's range after E0, ED, F0, F4. */
    if (have >= 2) {
        unsigned second = bytes[1];
        if ((lead == 0xE0 && second < 0xA0) || (lead == 0xF0 && second < 0x90))
            return LEX_UTF8_OVERLONG;
        if (lead == 0xED && second >= 0xA0)
            return LEX_UTF8_SURROGATE;
        if (lead == 0xF4 && second >= 0x90)
            return LEX_UTF8_TOO_LARGE;
    }
    if (have < need)
        return LEX_UTF8_TRUNCATED;
    uint32_t value = lead & (0x7Fu >> need);
    for (size_t i = 1; i < have; i++)
        value = value << 6 | (bytes[i] & 0x3Fu);
    *point = value;
    return LEX_UTF8_OK;
}

const char *lex_utf8_status_text(lex_utf8_status_t status)
{
    switch (status) {
    case LEX_UTF8_OK:           return "a well-formed sequence";
    case LEX_UTF8_TRUNCATED:    return "a truncated sequence";
    case LEX_UTF8_STRAY:        return "a continuation byte without a lead byte";
    case LEX_UTF8_OVERLONG:     return "an overlong encoding";
    case LEX_UTF8_SURROGATE:    return "an encoded surrogate";
    case LEX_UTF8_TOO_LARGE:    return "a code point past U+10FFFF";
    case LEX_UTF8_INVALID_BYTE: return "a byte no UTF-8 sequence holds";
    }
    return "an ill-formed sequence";
}

size_t lex_utf8_encode(uint32_t point, char out[LEX_UTF8_MAX])
{
    if (point < 0x80) {
        out[0] = (char)point;
        return 1;
    }
    if (point < 0x800) {
        out[0] = (char)(0xC0 | point >> 6);
        out[1] = (char)(0x80 | (point & 0x3F));
        return 2;
    }
    if (point < 0x10000) {
        out[0] = (char)(0xE0 | point >> 12);
        out[1] = (char)(0x80 | (point >> 6 & 0x3F));
        out[2] = (char)(0x80 | (point & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | point >> 18);
    out[1] = (char)(0x80 | (point >> 12 & 0x3F));
    out[2] = (char)(0x80 | (point >> 6 & 0x3F));
    out[3] = (char)(0x80 | (point & 0x3F));
    return 4;
}

/* bsearch comparisons of a code point (the key) with the tables' sorted
 * entries. */
static int compare_range(const void *key, const void *entry)
{
    uint32_t point = *(const uint32_t *)key;
    const lex_unicode_range_t *range = entry;
    return point < range->first ? -1 : point > range->last;
}

static int compare_class_range(const void *key, const void *entry)
{
    uint32_t point = *(const uint32_t *)key;
    const lex_unicode_class_range_t *range = entry;
    return point < range->first ? -1 : point > range->last;
}

static int compare_composite(const void *key, const void *entry)
{
    uint32_t point = *(const uint32_t *)key;
    const lex_unicode_composite_t *composite = entry;
    return point < composite->composite ? -1 : point > composite->composite;
}

/* The key is a pair of code points; the entry indexes a composite. */
static int compare_pair(const void *key, const void *entry)
{
    const uint32_t *pair = key;
    const lex_unicode_composite_t *composite = &lex_unicode_composites[*(const uint16_t *)entry];
    if (pair[0] != composite->first)
        return pair[0] < composite->first ? -1 : 1;
    return pair[1] < composite->second ? -1 : pair[1] > composite->second;
}

static int compare_homoglyph(const void *key, const void *entry)
{
    uint32_t point = *(const uint32_t *)key;
    const lex_unicode_homoglyph_t *glyph = entry;
    return point < glyph->point ? -1 : point > glyph->point;
}

static bool in_ranges(const lex_unicode_range_t *ranges, size_t count, uint32_t point)
{
    return bsearch(&point, ranges, count, sizeof(*ranges), compare_range) != NULL;
}

bool lex_unicode_ident_char(lex_ident_rules_t rules, uint32_t point, bool initial)
{
    switch (rules) {
    case LEX_IDENT_C99:
        return in_ranges(lex_unicode_c99_allowed, lex_unicode_c99_allowed_count, point) &&
               !(initial && in_ranges(lex_unicode_c99_digits, lex_unicode_c99_digits_count, point));
    case LEX_IDENT_C11:
        return in_ranges(lex_unicode_c11_allowed, lex_unicode_c11_allowed_count, point) &&
               !(initial && in_ranges(lex_unicode_c11_not_initial, lex_unicode_c11_not_initial_count, point));
    case LEX_IDENT_XID:
        return initial ? in_ranges(lex_unicode_xid_start, lex_unicode_xid_start_count, point)
                       : in_ranges(lex_unicode_xid_continue, lex_unicode_xid_continue_count, point);
    case LEX_IDENT_ASCII:
        break;
    }
    return false;
}

static unsigned combining_class(uint32_t point)
{
    const lex_unicode_class_range_t *range = bsearch(&point, lex_unicode_combining_classes, lex_unicode_combining_classes_count,
                                                     sizeof(*range), compare_class_range);
    return range ? range->value : 0;
}

static const lex_unicode_composite_t *composite_of(uint32_t point)
{
    return bsearch(&point, lex_unicode_composites, lex_unicode_composites_count, sizeof(lex_unicode_composites[0]), compare_composite);
}

/* The primary composite of `first` and `second`, 0 when there is none. */
static uint32_t compose(uint32_t first, uint32_t second)
{
    if (first >= HANGUL_L_BASE && first < HANGUL_L_BASE + HANGUL_L_COUNT && second >= HANGUL_V_BASE &&
        second < HANGUL_V_BASE + HANGUL_V_COUNT)
        return HANGUL_S_BASE + ((first - HANGUL_L_BASE) * HANGUL_V_COUNT + (second - HANGUL_V_BASE)) * HANGUL_T_COUNT;
    if (first >= HANGUL_S_BASE && first < HANGUL_S_BASE + HANGUL_S_COUNT && (first - HANGUL_S_BASE) % HANGUL_T_COUNT == 0 &&
        second > HANGUL_T_BASE && second < HANGUL_T_BASE + HANGUL_T_COUNT)
        return first + (second - HANGUL_T_BASE);
    const uint32_t pair[2] = {first, second};
    const uint16_t *index = bsearch(pair, lex_unicode_composites_by_pair, lex_unicode_composites_count, sizeof(*index), compare_pair);
    return index ? lex_unicode_composites[*index].composite : 0;
}

/* Appends the canonical decomposition of `point` (a character NFC keeps:
 * a primary composite or a Hangul syllable) to `out`; its length. */
static size_t decompose(uint32_t point, uint32_t *out)
{
    if (point >= HANGUL_S_BASE && point < HANGUL_S_BASE + HANGUL_S_COUNT) {
        uint32_t index = point - HANGUL_S_BASE;
        out[0] = HANGUL_L_BASE + index / HANGUL_N_COUNT;
        out[1] = HANGUL_V_BASE + index % HANGUL_N_COUNT / HANGUL_T_COUNT;
        if (index % HANGUL_T_COUNT == 0)
            return 2;
        out[2] = HANGUL_T_BASE + index % HANGUL_T_COUNT;
        return 3;
    }
    const lex_unicode_composite_t *entry = composite_of(point);
    if (!entry) {
        out[0] = point;
        return 1;
    }
    size_t length = decompose(entry->first, out);
    out[length] = entry->second;
    return length + 1;
}

/* UAX #15: NFC(s) == s.  The quick check settles a string without NFC_QC
 * No or Maybe characters; one with a Maybe character is normalized
 * (canonical decomposition, canonical ordering, canonical composition) and
 * compared. */
bool lex_unicode_is_nfc(const uint32_t *points, size_t count)
{
    bool maybe = false;
    unsigned last_class = 0;
    for (size_t i = 0; i < count; i++) {
        unsigned cc = combining_class(points[i]);
        if (in_ranges(lex_unicode_nfc_no, lex_unicode_nfc_no_count, points[i]) || (cc != 0 && last_class > cc))
            return false;
        maybe |= in_ranges(lex_unicode_nfc_maybe, lex_unicode_nfc_maybe_count, points[i]);
        last_class = cc;
    }
    if (!maybe)
        return true;

    uint32_t *work = malloc(count * UNICODE_DECOMPOSITION_MAX * sizeof(*work));
    if (!work)
        return true;
    size_t length = 0;
    for (size_t i = 0; i < count; i++)
        length += decompose(points[i], work + length);
    for (size_t i = 1; i < length; i++) {
        unsigned cc = combining_class(work[i]);
        for (size_t j = i; cc != 0 && j > 0 && combining_class(work[j - 1]) > cc; j--) {
            uint32_t moved = work[j];
            work[j] = work[j - 1];
            work[j - 1] = moved;
        }
    }
    size_t composed = 0, starter = 0;
    bool has_starter = false;
    unsigned previous_class = 0;
    for (size_t i = 0; i < length; i++) {
        unsigned cc = combining_class(work[i]);
        bool adjacent = has_starter && composed == starter + 1;
        if (has_starter && (adjacent || (previous_class != 0 && previous_class < cc))) {
            uint32_t pair = compose(work[starter], work[i]);
            if (pair) {
                work[starter] = pair;
                continue;
            }
        }
        if (cc == 0) {
            starter = composed;
            has_starter = true;
        }
        work[composed++] = work[i];
        previous_class = cc;
    }
    bool same = composed == count;
    for (size_t i = 0; same && i < count; i++)
        same = work[i] == points[i];
    free(work);
    return same;
}

const lex_unicode_homoglyph_t *lex_unicode_homoglyph(uint32_t point)
{
    return bsearch(&point, lex_unicode_homoglyphs, lex_unicode_homoglyphs_count, sizeof(lex_unicode_homoglyphs[0]), compare_homoglyph);
}
