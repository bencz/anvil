/* Screen fields (docs/SCREEN.md): the one place where the screen runtime
 * meets the items' storage.  A field is a screen item of its own picture
 * (`attr`, `length` bytes): what it shows is a MOVE of its FROM item into
 * it, and what is typed into it is stored into it and then MOVEd to its TO
 * item, through coblib's MOVE and numeric routines (move.c, numeric.c,
 * edit.c), so a screen field edits and de-edits as any item does. */
#include "term.h"
#include "cob_screen.h"
#include "numeric.h"

static bool numeric(const cob_screen_item *item)
{
    return item->attr && (cob_type_is_numeric(item->attr->type) || item->attr->type == COB_TYPE_NUMERIC_EDITED);
}

int32_t cob_screen_field_text(const cob_screen_item *item, const cob_field *data, char *out)
{
    if (!data)
        return 0;
    if (numeric(item) && (item->flags & COB_SCREEN_BLANK_ZERO)) {
        cob_decimal value;
        cob_decimal_set_field(&value, data);
        if (cob_decimal_is_zero(&value))
            return 0;
    }
    cob_field field = { (unsigned char *)out, item->attr, item->length };
    cob_move(data, &field);
    int32_t length = 0;
    while (length < item->length && out[length])
        length++;
    return length;
}

/* The text typed into a numeric field, read as NUMVAL reads text (cob_decimal_from_text): its digits with the decimal
 * point (',' with DECIMAL-POINT IS COMMA), negative with a minus sign, CR or DB anywhere. */
static void numeric_value(const cob_screen_item *item, const char *text, int32_t length, cob_decimal *value)
{
    cob_decimal_from_text(value, (const unsigned char *)text, length, (item->attr->flags & COB_FLAG_DECIMAL_COMMA) != 0);
}

void cob_screen_field_store(const cob_screen_item *item, const char *text, int32_t length)
{
    char own[COB_SCREEN_FIELD_MAX];
    cob_field field = { (unsigned char *)own, item->attr, item->length };
    if (numeric(item)) {
        cob_decimal value;
        numeric_value(item, text, length, &value);
        cob_decimal_get_field(&value, &field, 0);
    } else {
        int32_t copied = length < item->length ? length : item->length;
        cob_copy(own, text, (size_t)copied);
        cob_fill(own + copied, ' ', (size_t)(item->length - copied));
    }
    cob_move(&field, item->to);
}

void cob_screen_field_take(const cob_screen_item *item)
{
    if (item->from && item->from != item->to)
        cob_move(item->from, item->to);
}

bool cob_screen_field_numeric(const cob_screen_item *item)
{
    return numeric(item);
}
