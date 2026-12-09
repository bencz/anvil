/* PICTURE strings: expansion, category, size, digits and scale.
 *
 * The canonical form coblib edits with is lowercase and expanded, with '.'
 * the decimal point, ',' the comma and '$' the currency symbol whatever
 * DECIMAL-POINT IS COMMA and CURRENCY SIGN say (cob_attr carries those). */
#include "cobcy.h"
#include "../coblib/numeric.h"

#include <stdlib.h>
#include <string.h>

/* The largest repetition count, as in 9(n). */
enum { PICTURE_REPEAT_MAX = 65535 };

static void fail(char *error, size_t size, const char *text, const char *why)
{
    if (error)
        snprintf(error, size, "picture '%s': %s", text, why);
}

/* "9(3)x" is "999x"; NULL when a repetition is malformed. */
static char *expand(const char *text)
{
    size_t capacity = strlen(text) + 1;
    char *out = xmalloc(capacity);
    size_t length = 0;
    for (const char *p = text; *p; p++) {
        if (*p == '(') {
            if (!length)
                goto bad;
            char *end;
            long count = strtol(p + 1, &end, 10);
            if (end == p + 1 || *end != ')' || count < 1 || count > PICTURE_REPEAT_MAX)
                goto bad;
            char c = out[length - 1];
            if (length + (size_t)count + strlen(end) + 1 > capacity) {
                capacity = length + (size_t)count + strlen(end) + 1;
                out = xrealloc(out, capacity);
            }
            for (long i = 1; i < count; i++)
                out[length++] = c;
            p = end;
            continue;
        }
        if (length + 2 > capacity) {
            capacity *= 2;
            out = xrealloc(out, capacity);
        }
        out[length++] = *p;
    }
    out[length] = '\0';
    return out;
bad:
    free(out);
    return NULL;
}

bool picture_parse(const char *text, bool decimal_comma, char currency, picture *out, char *error, size_t error_size)
{
    memset(out, 0, sizeof *out);
    char *pic = expand(text);
    if (!pic) {
        fail(error, error_size, text, "malformed repetition");
        return false;
    }
    char lower_currency = (char)(currency >= 'A' && currency <= 'Z' ? currency - 'A' + 'a' : currency);
    for (char *p = pic; *p; p++) {
        if (*p >= 'A' && *p <= 'Z')
            *p = (char)(*p - 'A' + 'a');
        if (currency != '$' && *p == lower_currency)
            *p = '$';
        else if (decimal_comma && *p == '.')
            *p = ',';
        else if (decimal_comma && *p == ',')
            *p = '.';
    }
    size_t length = strlen(pic);
    int count_a = 0, count_x = 0, count_9 = 0, count_insert = 0, count_edit = 0, count_s = 0, count_v = 0, count_p = 0;
    int count_point = 0, count_n = 0;
    for (size_t i = 0; i < length; i++) {
        char c = pic[i];
        switch (c) {
        case 'a':
            count_a++;
            break;
        case 'x':
            count_x++;
            break;
        case '9':
            count_9++;
            break;
        case 'n':
            count_n++;
            break;
        case 's':
            count_s++;
            break;
        case 'v':
            count_v++;
            break;
        case 'p':
            count_p++;
            break;
        case 'b':
        case '0':
        case '/':
            count_insert++;
            break;
        case '.':
            count_point++;
            count_edit++;
            break;
        case ',':
        case 'z':
        case '*':
        case '+':
        case '-':
        case '$':
            count_edit++;
            break;
        case 'c':
        case 'd':
            if (pic[i + 1] != (c == 'c' ? 'r' : 'b')) {
                fail(error, error_size, text, "invalid character");
                free(pic);
                return false;
            }
            count_edit++;
            i++;
            break;
        default:
            fail(error, error_size, text, "invalid character");
            free(pic);
            return false;
        }
    }
    if (count_n) {
        fail(error, error_size, text, "national items (N) are not supported");
        free(pic);
        return false;
    }
    if (count_s > 1 || count_v > 1 || count_point > 1 || (count_v && count_point)) {
        fail(error, error_size, text, "more than one sign or decimal point");
        free(pic);
        return false;
    }
    if (count_s && pic[0] != 's') {
        fail(error, error_size, text, "S must come first");
        free(pic);
        return false;
    }
    if (count_a + count_x > 0) {
        if (count_s || count_v || count_p || count_edit) {
            fail(error, error_size, text, "A and X mix only with 9, B, 0 and /");
            free(pic);
            return false;
        }
        out->size = (int)length;
        if (count_insert)
            out->category = CAT_ALPHANUMERIC_EDITED;
        else if (count_x == 0 && count_9 == 0)
            out->category = CAT_ALPHABETIC;
        else
            out->category = CAT_ALPHANUMERIC;
        if (out->category == CAT_ALPHANUMERIC_EDITED)
            out->edited = pic;
        else
            free(pic);
        return true;
    }

    /* Numeric or numeric edited: the digit positions and scale are coblib's
     * (edit.c), which edits by the same rules.  The P positions stand at
     * one end of the digits. */
    int plus = 0, minus = 0;
    for (size_t i = 0; i < length; i++) {
        plus += pic[i] == '+';
        minus += pic[i] == '-';
    }
    cob_picture_digits scanned = cob_picture_scan(pic);
    if (scanned.scaling_left && scanned.scaling_right) {
        fail(error, error_size, text, "P on both sides of the digits");
        free(pic);
        return false;
    }
    int digits = scanned.digits;
    int scale = scanned.scale;
    if (digits == 0) {
        fail(error, error_size, text, "no digit position");
        free(pic);
        return false;
    }
    if (digits + scanned.scaling_left + scanned.scaling_right > COB_DIGITS_MAX) {
        /* Each P is a digit position toward the limit (ISO 1989). */
        char why[64];
        snprintf(why, sizeof why, "more than %d digit positions", COB_DIGITS_MAX);
        fail(error, error_size, text, why);
        free(pic);
        return false;
    }
    out->digits = digits;
    out->scale = scale;
    out->is_signed = count_s || plus || minus || strstr(pic, "cr") || strstr(pic, "db");
    bool edited = count_edit || count_insert;
    out->category = edited ? CAT_NUMERIC_EDITED : CAT_NUMERIC;
    if (edited) {
        if (length > COB_PICTURE_MAX) {
            char why[64];
            snprintf(why, sizeof why, "an edited picture longer than %d characters", COB_PICTURE_MAX);
            fail(error, error_size, text, why);
            free(pic);
            return false;
        }
        int size = 0;
        for (size_t i = 0; i < length; i++)
            if (pic[i] != 'v' && pic[i] != 'p')
                size++;
        out->size = size;
        out->edited = pic;
    } else {
        out->size = digits;
        free(pic);
    }
    return true;
}
