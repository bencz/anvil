/* MOVE: every category pair the standard defines. */
#include "numeric.h"

void cob_move_bytes(cob_field *target, const unsigned char *data, int32_t size)
{
    int32_t count = size < target->size ? size : target->size;
    if (count < 0)
        count = 0;
    if (target->attr->flags & COB_FLAG_JUSTIFIED) {
        int32_t pad = target->size - count;
        cob_copy(target->data + pad, data + (size - count), (size_t)count);
        cob_fill(target->data, ' ', (size_t)pad);
        return;
    }
    cob_copy(target->data, data, (size_t)count);
    cob_fill(target->data + count, ' ', (size_t)(target->size - count));
}

static void fill_pattern(cob_field *target, const cob_field *pattern)
{
    if (pattern->size <= 0) {
        cob_fill(target->data, ' ', (size_t)target->size);
        return;
    }
    for (int32_t i = 0; i < target->size; i++)
        target->data[i] = pattern->data[i % pattern->size];
}

static bool is_edited_numeric(int type)
{
    return type == COB_TYPE_NUMERIC_EDITED;
}

static bool all_digits(const cob_field *pattern)
{
    for (int32_t i = 0; i < pattern->size; i++)
        if (!cob_is_digit(pattern->data[i]))
            return false;
    return pattern->size > 0;
}

/* An ALL literal moved to a numeric or numeric edited item as a number: the literal repeated over the receiver's
 * digit positions, its decimal point where the receiver's is (MOVE ALL "1" TO a 9V99 item stores 1.11). */
static void move_repeated_number(const cob_field *pattern, cob_field *target)
{
    const cob_attr *attr = target->attr;
    int32_t digits = attr->digits > 0 ? attr->digits : pattern->size;
    int32_t scale = attr->scale > 0 && attr->scale <= digits ? attr->scale : 0;
    unsigned char text[COB_DECIMAL_DIGITS_MAX + 1];
    if (digits > COB_DECIMAL_DIGITS_MAX - 1)
        digits = COB_DECIMAL_DIGITS_MAX - 1;
    bool comma = attr->flags & COB_FLAG_DECIMAL_COMMA;
    int32_t length = 0;
    for (int32_t i = 0; i < digits; i++) {
        if (i == digits - scale && scale > 0)
            text[length++] = comma ? ',' : '.';
        text[length++] = pattern->data[i % pattern->size];
    }
    cob_attr text_attr = { COB_TYPE_ALPHANUMERIC, 0, 0, (uint8_t)(attr->flags & COB_FLAG_DECIMAL_COMMA), attr->currency, NULL };
    cob_field number = { text, &text_attr, length };
    cob_move(&number, target);
}

/* A figurative constant or ALL literal: ZERO to a numeric item is 0; an ALL literal of digits to a numeric or numeric
 * edited item is its repeated number; any other pattern fills the receiver's characters (an item of DISPLAY or edited
 * storage), or is the number its repetition reads as for a binary, packed or floating item, which the compiler
 * refuses SPACE, QUOTE, HIGH-VALUE and LOW-VALUE. */
static void move_figurative(const cob_field *source, cob_field *target)
{
    int type = target->attr->type;
    if ((source->attr->flags & COB_FLAG_ZERO) && (cob_type_is_numeric(type) || is_edited_numeric(type))) {
        cob_set_int(target, 0, 0, 0);
        return;
    }
    bool character_storage = type == COB_TYPE_NUMERIC_DISPLAY || is_edited_numeric(type);
    if ((cob_type_is_numeric(type) || is_edited_numeric(type)) && (all_digits(source) || !character_storage)) {
        move_repeated_number(source, target);
        return;
    }
    if (type == COB_TYPE_ALPHANUMERIC_EDITED) {
        /* The pattern fills the receiver's character positions; its
         * insertion characters stay. */
        unsigned char *text = cob_alloc((size_t)target->size + 1);
        cob_field filled = { text, target->attr, target->size };
        fill_pattern(&filled, source);
        cob_edit_alphanumeric(target, text, target->size);
        cob_free(text);
        return;
    }
    fill_pattern(target, source);
}

/* The digit string of a numeric sender, as an alphanumeric receiver takes it. */
static void move_numeric_to_alphanumeric(const cob_field *source, cob_field *target)
{
    unsigned char text[COB_DECIMAL_DIGITS_MAX];
    int32_t count = cob_numeric_digit_text(source, text);
    if (target->attr->type == COB_TYPE_ALPHANUMERIC_EDITED)
        cob_edit_alphanumeric(target, text, count);
    else
        cob_move_bytes(target, text, count);
}

void cob_move(const cob_field *source, cob_field *target)
{
    int from = source->attr->type;
    int to = target->attr->type;
    if (from == COB_TYPE_ALL) {
        move_figurative(source, target);
        return;
    }
    if (from == COB_TYPE_GROUP && (to == COB_TYPE_ALPHANUMERIC || to == COB_TYPE_ALPHABETIC)) {
        /* A group sender moves its bytes; a JUSTIFIED receiver aligns them. */
        cob_move_bytes(target, source->data, source->size);
        return;
    }
    if (from == COB_TYPE_GROUP || to == COB_TYPE_GROUP || from == COB_TYPE_POINTER || to == COB_TYPE_POINTER) {
        int32_t count = source->size < target->size ? source->size : target->size;
        cob_copy(target->data, source->data, (size_t)count);
        if (count < target->size)
            cob_fill(target->data + count, ' ', (size_t)(target->size - count));
        return;
    }
    bool target_numeric = cob_type_is_numeric(to) || is_edited_numeric(to);
    if (cob_type_is_numeric(from)) {
        if (!target_numeric) {
            move_numeric_to_alphanumeric(source, target);
            return;
        }
        if (cob_field_is_float(source) && to != COB_TYPE_NUMERIC_DECIMAL) {
            cob_set_double(target, cob_get_double(source), 0);
            return;
        }
        cob_decimal d;
        cob_decimal_set_field(&d, source);
        cob_decimal_require_value(&d);
        cob_decimal_get_field(&d, target, 0);
        return;
    }
    if (target_numeric) {
        cob_decimal d;
        cob_decimal_set_field(&d, source);
        if (from != COB_TYPE_NUMERIC_EDITED && (target->attr->flags & COB_FLAG_DECIMAL_COMMA))
            cob_decimal_from_text(&d, source->data, source->size, 1);
        cob_decimal_get_field(&d, target, 0);
        return;
    }
    if (to == COB_TYPE_ALPHANUMERIC_EDITED) {
        cob_edit_alphanumeric(target, source->data, source->size);
        return;
    }
    cob_move_bytes(target, source->data, source->size);
}

void cob_replicate(unsigned char *base, int32_t size, int32_t count)
{
    for (int32_t i = 1; i <= count; i++)
        cob_copy(base + (size_t)i * (size_t)size, base, (size_t)size);
}
