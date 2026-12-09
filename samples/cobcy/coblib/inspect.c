/* INSPECT.  The phrases are collected, each with the region its BEFORE and
 * AFTER INITIAL phrases give (found in the item's content before any
 * replacement), and run at cob_inspect_finish in one left-to-right pass:
 * at each position the phrases are tried in the order written, and the
 * first that matches there consumes its characters.  TALLYING phrases run
 * before REPLACING ones, as INSPECT ... TALLYING ... REPLACING is the two
 * statements in turn.  The operands are only referenced: they stay valid
 * for the statement. */
#include "numeric.h"

enum { INSPECT_PHRASES_MAX = 128 };

typedef enum phrase_kind {
    PHRASE_TALLY,
    PHRASE_REPLACE
} phrase_kind;

typedef struct phrase {
    phrase_kind kind;
    int32_t mode;
    const unsigned char *pattern;
    int32_t pattern_size;
    cob_field by;
    cob_field counter;
    int32_t start;
    int32_t end;
    int32_t next_leading;
    bool done;
    int64_t count;
} phrase;

static struct {
    /* A signed numeric DISPLAY item is inspected as its digits: the
     * overpunched byte (sign_position) holds its digit until the end. */
    int32_t sign_position;
    bool negative;
    cob_field target;
    unsigned char *original;
    int32_t original_capacity;
    int32_t start;
    int32_t end;
    cob_field counter;
    int32_t phrase_count;
    phrase phrases[INSPECT_PHRASES_MAX];
} inspect;

/* The first position of `pattern` in the original content, or -1. */
static int32_t find(const cob_field *pattern)
{
    int32_t size = pattern->size;
    int32_t length = inspect.target.size;
    if (size <= 0)
        return -1;
    for (int32_t i = 0; i + size <= length; i++)
        if (cob_memcmp(inspect.original + i, pattern->data, (size_t)size) == 0)
            return i;
    return -1;
}

void cob_inspect_init(cob_field *target)
{
    inspect.target = *target;
    inspect.sign_position = -1;
    const cob_attr *attr = target->attr;
    if (attr->type == COB_TYPE_NUMERIC_DISPLAY && (attr->flags & COB_FLAG_SIGNED) && target->size > 0) {
        bool leading = attr->flags & COB_FLAG_SIGN_LEADING;
        if (attr->flags & COB_FLAG_SIGN_SEPARATE) {
            if (leading)
                inspect.target.data++;
            inspect.target.size--;
        } else {
            int32_t at = leading ? 0 : target->size - 1;
            int digit = cob_overpunch_digit(target->data[at], &inspect.negative);
            if (digit >= 0)
                target->data[at] = (unsigned char)('0' + digit);
            inspect.sign_position = at;
        }
    }
    target = &inspect.target;
    int32_t size = target->size > 0 ? target->size : 0;
    if (size > inspect.original_capacity) {
        cob_free(inspect.original);
        inspect.original = cob_alloc((size_t)size);
        inspect.original_capacity = size;
    }
    cob_copy(inspect.original, target->data, (size_t)size);
    inspect.start = 0;
    inspect.end = size;
    inspect.phrase_count = 0;
}

void cob_inspect_before(const cob_field *delimiter)
{
    int32_t at = find(delimiter);
    if (at >= 0 && at < inspect.end)
        inspect.end = at;
}

void cob_inspect_after(const cob_field *delimiter)
{
    int32_t at = find(delimiter);
    int32_t from = at < 0 ? inspect.target.size : at + delimiter->size;
    if (from > inspect.start)
        inspect.start = from;
}

void cob_inspect_tally_target(cob_field *counter)
{
    inspect.counter = *counter;
}

static phrase *add_phrase(phrase_kind kind, int32_t mode, const cob_field *pattern)
{
    if (inspect.phrase_count == INSPECT_PHRASES_MAX)
        cob_runtime_error("too many INSPECT phrases");
    phrase *p = &inspect.phrases[inspect.phrase_count++];
    cob_fill(p, 0, sizeof *p);
    p->kind = kind;
    p->mode = pattern ? mode : COB_INSPECT_CHARACTERS;
    if (pattern) {
        p->pattern = pattern->data;
        p->pattern_size = pattern->size;
        p->done = pattern->size <= 0;
    } else
        p->pattern_size = 1;
    p->start = inspect.start;
    p->end = inspect.end;
    p->next_leading = inspect.start;
    inspect.start = 0;
    inspect.end = inspect.target.size;
    return p;
}

void cob_inspect_tally(int32_t mode, const cob_field *pattern)
{
    phrase *p = add_phrase(PHRASE_TALLY, mode, pattern);
    p->counter = inspect.counter;
}

void cob_inspect_replace(int32_t mode, const cob_field *pattern, const cob_field *by)
{
    phrase *p = add_phrase(PHRASE_REPLACE, mode, pattern);
    p->by = *by;
}

static bool matches(const phrase *p, int32_t position)
{
    if (p->done || position < p->start || position + p->pattern_size > p->end)
        return false;
    if (p->mode == COB_INSPECT_LEADING && position != p->next_leading)
        return false;
    if (p->mode == COB_INSPECT_CHARACTERS)
        return true;
    return cob_memcmp(inspect.original + position, p->pattern, (size_t)p->pattern_size) == 0;
}

/* The replacement's byte at `i`: an ALL or figurative operand repeats. */
static unsigned char by_byte(const phrase *p, int32_t i)
{
    if (p->by.size <= 0)
        return ' ';
    return p->by.data[i % p->by.size];
}

static void apply(phrase *p, int32_t position)
{
    if (p->kind == PHRASE_TALLY)
        p->count++;
    else
        for (int32_t i = 0; i < p->pattern_size; i++)
            inspect.target.data[position + i] = by_byte(p, i);
    if (p->mode == COB_INSPECT_LEADING)
        p->next_leading = position + p->pattern_size;
    if (p->mode == COB_INSPECT_FIRST)
        p->done = true;
}

static void run(phrase_kind kind)
{
    int32_t size = inspect.target.size;
    for (int32_t position = 0; position < size;) {
        bool matched = false;
        for (int32_t i = 0; i < inspect.phrase_count && !matched; i++) {
            phrase *p = &inspect.phrases[i];
            if (p->kind != kind || !matches(p, position))
                continue;
            apply(p, position);
            position += p->pattern_size;
            matched = true;
        }
        if (!matched)
            position++;
    }
}

static void add_to_counter(cob_field *counter, int64_t count)
{
    cob_set_int(counter, cob_get_integer(counter) + count, 0, 0);
}

void cob_inspect_finish(void)
{
    run(PHRASE_TALLY);
    run(PHRASE_REPLACE);
    if (inspect.sign_position >= 0 && inspect.negative) {
        unsigned char *c = &inspect.target.data[inspect.sign_position];
        if (cob_is_digit(*c))
            *c = (unsigned char)(*c + COB_OVERPUNCH_NEGATIVE);
    }
    inspect.sign_position = -1;
    for (int32_t i = 0; i < inspect.phrase_count; i++) {
        phrase *p = &inspect.phrases[i];
        if (p->kind == PHRASE_TALLY)
            add_to_counter(&p->counter, p->count);
    }
    inspect.phrase_count = 0;
}

void cob_inspect_converting(const cob_field *from, const cob_field *to)
{
    int32_t start = inspect.start;
    int32_t end = inspect.end;
    inspect.start = 0;
    inspect.end = inspect.target.size;
    int32_t from_size = from->size;
    for (int32_t position = start; position < end; position++) {
        unsigned char c = inspect.original[position];
        for (int32_t i = 0; i < from_size; i++) {
            if (from->data[i] == c) {
                inspect.target.data[position] = to->size > 0 ? to->data[i % to->size] : ' ';
                break;
            }
        }
    }
}
