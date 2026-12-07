/* PICTURE strings: expansion of repeat counts and classification. */
#include "cobcy.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { PICTURE_REPEAT_MAX = 65535 };

/* "x(3)9(2)" becomes "xxx99". */
static char *expand(const char *source)
{
    size_t capacity = strlen(source) + 1;
    size_t length = 0;
    char *text = xcalloc(capacity, 1);
    char previous = 'x';
    for (const char *p = source; *p;) {
        if (*p == '(') {
            char *end;
            errno = 0;
            unsigned long count = strtoul(p + 1, &end, 10);
            if (end == p + 1 || *end != ')' || count == 0 || count > PICTURE_REPEAT_MAX || errno) {
                cob_error("invalid repeat count in picture '%s'", source);
                count = 1;
            }
            if (length + count + strlen(end) + 1 > capacity) {
                capacity = length + count + strlen(end) + 1;
                text = xrealloc(text, capacity);
            }
            memset(text + length, previous, count - 1);
            length += count - 1;
            p = *end == ')' ? end + 1 : end;
            continue;
        }
        if (*p != ')')
            text[length++] = *p;
        previous = *p++;
    }
    text[length] = '\0';
    return text;
}

bool picture_set(picture *pic, const char *source)
{
    memset(pic, 0, sizeof *pic);
    pic->text = expand(source);
    for (const char *p = pic->text; *p; p++) {
        char c = *p;
        if (!strchr(COB_INSERTION_CHARACTERS, c))
            pic->size++;
        if (c == 'x' || c == 'a')
            pic->kind = PIC_STRING;
        else if (strchr("90z*$+-", c)) {
            if (pic->kind == PIC_UNDEFINED)
                pic->kind = PIC_INTEGER;
        } else if (c == 'v' || c == '.') {
            /* The implied or the printed decimal point. */
            if (pic->kind != PIC_STRING)
                pic->kind = PIC_FLOAT;
        }
    }
    if (picture_is_numeric(pic) && strchr(pic->text, 'p')) {
        cob_error("picture '%s': scaling positions (P) are not supported", source);
        return false;
    }
    const char *point = strpbrk(pic->text, ".v");
    char floating = cob_picture_floating(pic->text);
    if (picture_is_numeric(pic) && point && floating && strchr(point, floating)) {
        cob_error("picture '%s': a floating insertion after the decimal point is not supported", source);
        return false;
    }
    cob_picture_digits digits = cob_picture_scan(pic->text);
    pic->digits_before = digits.before;
    pic->digits_after = digits.after;
    pic->is_signed = digits.is_signed;
    if (pic->kind == PIC_UNDEFINED) {
        cob_error("cannot determine the type of picture '%s'", source);
        return false;
    }
    if (picture_is_numeric(pic) && strlen(pic->text) > COB_NUMERIC_PICTURE_MAX) {
        cob_error("numeric picture '%s' is longer than %d characters", source, COB_NUMERIC_PICTURE_MAX);
        return false;
    }
    if (pic->kind == PIC_INTEGER && pic->digits_before > COB_INTEGER_DIGITS_MAX)
        cob_warning("picture '%s' has more digits than a 64-bit integer holds", source);
    return true;
}
