/* STRING and UNSTRING.  The state of the statement running is static (one
 * runs at a time); its operands are only referenced, valid for the
 * statement.  POINTER, COUNT IN and TALLYING items are integers. */
#include "numeric.h"

enum { UNSTRING_DELIMITERS_MAX = 64 };

static const cob_attr alphanumeric_attr = { COB_TYPE_ALPHANUMERIC, 0, 0, 0, '$', NULL };

static void set_integer(cob_field *field, int64_t value)
{
    cob_set_int(field, value, 0, 0);
}

static struct {
    cob_field target;
    cob_field *pointer;
    int64_t position;
    bool overflow;
    const unsigned char *delimiter;
    int32_t delimiter_size;
} string;

void cob_string_init(cob_field *target, cob_field *pointer)
{
    string.target = *target;
    string.pointer = pointer;
    string.position = pointer ? cob_get_integer(pointer) : 1;
    string.overflow = string.position < 1 || string.position > target->size;
    string.delimiter = NULL;
    string.delimiter_size = 0;
}

void cob_string_delimited(const cob_field *delimiter)
{
    string.delimiter = delimiter ? delimiter->data : NULL;
    string.delimiter_size = delimiter ? delimiter->size : 0;
}

void cob_string_append(const cob_field *source)
{
    if (string.overflow)
        return;
    int32_t length = source->size;
    if (string.delimiter && string.delimiter_size > 0) {
        for (int32_t i = 0; i + string.delimiter_size <= source->size; i++) {
            if (cob_memcmp(source->data + i, string.delimiter, (size_t)string.delimiter_size) == 0) {
                length = i;
                break;
            }
        }
    }
    for (int32_t i = 0; i < length; i++) {
        if (string.position > string.target.size) {
            string.overflow = true;
            return;
        }
        string.target.data[string.position - 1] = source->data[i];
        string.position++;
    }
}

int32_t cob_string_finish(void)
{
    if (string.pointer)
        set_integer(string.pointer, string.position);
    return string.overflow;
}

typedef struct unstring_delimiter {
    const unsigned char *data;
    int32_t size;
    bool all;
} unstring_delimiter;

static struct {
    cob_field source;
    cob_field *pointer;
    int64_t position;
    bool overflow;
    int64_t fields;
    int32_t delimiter_count;
    unstring_delimiter delimiters[UNSTRING_DELIMITERS_MAX];
} unstring;

void cob_unstring_init(const cob_field *source, cob_field *pointer)
{
    unstring.source = *source;
    unstring.pointer = pointer;
    unstring.position = pointer ? cob_get_integer(pointer) : 1;
    unstring.overflow = unstring.position < 1 || unstring.position > source->size;
    unstring.fields = 0;
    unstring.delimiter_count = 0;
}

void cob_unstring_delimiter(const cob_field *delimiter, int32_t all)
{
    if (unstring.delimiter_count == UNSTRING_DELIMITERS_MAX)
        cob_runtime_error("too many UNSTRING delimiters");
    unstring_delimiter *d = &unstring.delimiters[unstring.delimiter_count++];
    d->data = delimiter->data;
    d->size = delimiter->size;
    d->all = all != 0;
}

/* The delimiter matching at `at` (the first written wins), or -1. */
static int32_t delimiter_at(int32_t at)
{
    for (int32_t i = 0; i < unstring.delimiter_count; i++) {
        const unstring_delimiter *d = &unstring.delimiters[i];
        if (d->size > 0 && at + d->size <= unstring.source.size && cob_memcmp(unstring.source.data + at, d->data, (size_t)d->size) == 0)
            return i;
    }
    return -1;
}

void cob_unstring_into(cob_field *target, cob_field *delimiter, cob_field *count)
{
    if (unstring.overflow || unstring.position > unstring.source.size)
        return;
    int32_t start = (int32_t)unstring.position - 1;
    int32_t size = unstring.source.size;
    int32_t end = size;
    int32_t next = size;
    int32_t found = -1;
    if (unstring.delimiter_count == 0) {
        int32_t width = target->size;
        if (target->attr->type == COB_TYPE_NUMERIC_DISPLAY && (target->attr->flags & COB_FLAG_SIGN_SEPARATE))
            width--;
        end = start + width < size ? start + width : size;
        next = end;
    } else {
        for (int32_t at = start; at < size; at++) {
            found = delimiter_at(at);
            if (found >= 0) {
                const unstring_delimiter *d = &unstring.delimiters[found];
                end = at;
                next = at + d->size;
                while (d->all && next + d->size <= size && cob_memcmp(unstring.source.data + next, d->data, (size_t)d->size) == 0)
                    next += d->size;
                break;
            }
        }
    }
    cob_field part = { unstring.source.data + start, &alphanumeric_attr, end - start };
    cob_move(&part, target);
    if (delimiter) {
        static unsigned char nothing[1];
        cob_field matched = { nothing, &alphanumeric_attr, 0 };
        if (found >= 0) {
            matched.data = (unsigned char *)unstring.delimiters[found].data;
            matched.size = unstring.delimiters[found].size;
        }
        cob_move(&matched, delimiter);
    }
    if (count)
        set_integer(count, end - start);
    unstring.position = next + 1;
    unstring.fields++;
}

int32_t cob_unstring_finish(cob_field *tallying)
{
    if (unstring.position <= unstring.source.size)
        unstring.overflow = true;
    if (unstring.pointer)
        set_integer(unstring.pointer, unstring.position);
    if (tallying)
        set_integer(tallying, cob_get_integer(tallying) + unstring.fields);
    return unstring.overflow;
}
