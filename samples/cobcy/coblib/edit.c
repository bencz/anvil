/* Editing: numeric edited items (editing and de-editing) and alphanumeric
 * edited items, by the PICTURE clause's editing rules (ISO 1989). */
#include "numeric.h"

/* A numeric edited picture: its floating insertion string (a '+', '-' or
 * '$' written at least twice, only insertion characters and the decimal
 * point between them; the first occurrence holds no digit), and its digit
 * positions ('9', 'z', '*' and the floating string's other occurrences). */
typedef struct picture_plan {
    char floating;
    int32_t floating_first;
    int32_t floating_last;
    int32_t digits;
    int32_t scale;
    int32_t scaling_left;
    int32_t scaling_right;
    bool has_nine;
    bool suppresses;
    char fill;
} picture_plan;

static bool is_insertion(char c)
{
    return c == ',' || c == 'b' || c == '0' || c == '/' || c == '.' || c == 'v';
}

static bool is_floating_candidate(char c)
{
    return c == '+' || c == '-' || c == '$';
}

static picture_plan plan_picture(const char *picture)
{
    picture_plan plan = {0, -1, -1, 0, 0, 0, 0, false, false, ' '};
    int32_t length = (int32_t)cob_strlen(picture);
    for (int32_t i = 0; i < length && plan.floating == 0; i++) {
        char c = picture[i];
        if (!is_floating_candidate(c))
            continue;
        int32_t last = i;
        for (int32_t j = i + 1; j < length && (picture[j] == c || is_insertion(picture[j])); j++)
            if (picture[j] == c)
                last = j;
        if (last > i) {
            /* Simple insertion characters right after the string are part of it. */
            while (last + 1 < length && is_insertion(picture[last + 1]))
                last++;
            plan.floating = c;
            plan.floating_first = i;
            plan.floating_last = last;
        }
    }
    bool seen_point = false, seen_digit = false;
    int32_t after = 0, p_left = 0, p_right = 0;
    for (int32_t i = 0; i < length; i++) {
        char c = picture[i];
        bool digit = c == '9' || c == 'z' || c == '*' || (c == plan.floating && i > plan.floating_first && i <= plan.floating_last);
        if (digit) {
            plan.digits++;
            seen_digit = true;
            if (seen_point)
                after++;
        }
        plan.has_nine |= c == '9';
        plan.suppresses |= c == 'z' || c == '*';
        if (c == '*')
            plan.fill = '*';
        if (c == '.' || c == 'v')
            seen_point = true;
        if (c == 'p') {
            if (seen_digit)
                p_right++;
            else
                p_left++;
        }
        if ((c == 'c' && picture[i + 1] == 'r') || (c == 'd' && picture[i + 1] == 'b'))
            i++;
    }
    plan.suppresses |= plan.floating != 0;
    plan.scale = p_left > 0 ? p_left + plan.digits : p_right > 0 ? -p_right : after;
    plan.scaling_left = p_left;
    plan.scaling_right = p_right;
    return plan;
}

cob_picture_digits cob_picture_scan(const char *picture)
{
    picture_plan plan = plan_picture(picture);
    cob_picture_digits result = {plan.digits, plan.scale, plan.scaling_left, plan.scaling_right};
    return result;
}

static unsigned char point_character(const cob_attr *attr, char c)
{
    if (attr->flags & COB_FLAG_DECIMAL_COMMA)
        return c == '.' ? ',' : '.';
    return (unsigned char)c;
}

static void store_edited(cob_field *target, const unsigned char *text, int32_t length)
{
    int32_t count = length < target->size ? length : target->size;
    cob_copy(target->data, text, (size_t)count);
    if (count < target->size)
        cob_fill(target->data + count, ' ', (size_t)(target->size - count));
}

void cob_edit_number(cob_field *target, const char *digits, int32_t count, bool negative)
{
    const cob_attr *attr = target->attr;
    const char *picture = attr->picture;
    picture_plan plan = plan_picture(picture);
    unsigned char currency = attr->currency ? attr->currency : '$';
    char positions[COB_PICTURE_MAX];
    int32_t digit_count = plan.digits < COB_PICTURE_MAX ? plan.digits : COB_PICTURE_MAX;
    bool zero = true;
    for (int32_t i = 0; i < digit_count; i++) {
        int32_t from = count - digit_count + i;
        positions[i] = from >= 0 ? digits[from] : '0';
        zero &= positions[i] == '0';
    }
    negative &= !zero;
    unsigned char out[COB_PICTURE_MAX + 2];
    int32_t length = 0;
    int32_t picture_length = (int32_t)cob_strlen(picture);
    if (picture_length > COB_PICTURE_MAX)
        picture_length = COB_PICTURE_MAX;

    if (zero && ((attr->flags & COB_FLAG_BLANK_ZERO) || (!plan.has_nine && plan.suppresses))) {
        bool stars = plan.fill == '*' && !(attr->flags & COB_FLAG_BLANK_ZERO);
        for (int32_t i = 0; i < picture_length; i++) {
            char c = picture[i];
            if (c == 'v' || c == 'p')
                continue;
            out[length++] = stars ? (c == '.' ? point_character(attr, '.') : '*') : ' ';
        }
        store_edited(target, out, length);
        return;
    }

    bool suppress = plan.suppresses;
    int32_t next = 0;
    int32_t last_fill = -1;
    for (int32_t i = 0; i < picture_length; i++) {
        char c = picture[i];
        bool in_floating = plan.floating && i >= plan.floating_first && i <= plan.floating_last;
        if (in_floating && c == plan.floating) {
            if (i == plan.floating_first) {
                last_fill = length;
                out[length++] = ' ';
                continue;
            }
            char d = next < digit_count ? positions[next++] : '0';
            if (suppress && d == '0') {
                last_fill = length;
                out[length++] = ' ';
            } else {
                suppress = false;
                out[length++] = (unsigned char)d;
            }
            continue;
        }
        switch (c) {
        case '9':
            out[length++] = (unsigned char)(next < digit_count ? positions[next++] : '0');
            suppress = false;
            break;
        case 'z':
        case '*': {
            char d = next < digit_count ? positions[next++] : '0';
            if (suppress && d == '0')
                out[length++] = c == '*' ? '*' : ' ';
            else {
                suppress = false;
                out[length++] = (unsigned char)d;
            }
            break;
        }
        case ',':
        case '/':
        case '0':
        case 'b':
            if (suppress) {
                if (in_floating)
                    last_fill = length;
                out[length++] = (unsigned char)plan.fill;
            } else
                out[length++] = c == 'b' ? ' ' : c == ',' ? point_character(attr, ',') : (unsigned char)c;
            break;
        case '.':
            out[length++] = point_character(attr, '.');
            suppress = false;
            break;
        case 'v':
            suppress = false;
            break;
        case 'p':
            break;
        case '+':
            out[length++] = negative ? '-' : '+';
            break;
        case '-':
        case 's':
            out[length++] = negative ? '-' : ' ';
            break;
        case '$':
            out[length++] = currency;
            break;
        case 'c':
        case 'd':
            if (picture[i + 1] == (c == 'c' ? 'r' : 'b')) {
                out[length++] = negative ? (unsigned char)cob_to_upper(c) : ' ';
                out[length++] = negative ? (c == 'c' ? 'R' : 'B') : ' ';
                i++;
            } else
                out[length++] = (unsigned char)c;
            break;
        default:
            out[length++] = (unsigned char)c;
            break;
        }
    }
    if (plan.floating && last_fill >= 0) {
        unsigned char symbol = plan.floating == '$' ? currency : negative ? '-' : plan.floating == '+' ? '+' : ' ';
        out[last_fill] = symbol;
    }
    store_edited(target, out, length);
}

void cob_de_edit(const cob_field *field, cob_decimal *out)
{
    const char *picture = field->attr->picture;
    picture_plan plan = plan_picture(picture);
    unsigned char digits[COB_PICTURE_MAX];
    int32_t count = 0;
    bool negative = false;
    int32_t at = 0;
    int32_t picture_length = (int32_t)cob_strlen(picture);
    for (int32_t i = 0; i < picture_length && at < field->size; i++) {
        char c = picture[i];
        if (c == 'v' || c == 'p')
            continue;
        unsigned char byte = field->data[at++];
        bool in_floating = plan.floating && i >= plan.floating_first && i <= plan.floating_last;
        if (in_floating && byte == '-')
            negative = true;
        bool digit = c == '9' || c == 'z' || c == '*' || (in_floating && c == plan.floating && i > plan.floating_first);
        if (digit && count < COB_PICTURE_MAX)
            digits[count++] = cob_is_digit(byte) ? byte : '0';
        else if ((c == '+' || c == '-' || c == 's') && byte == '-')
            negative = true;
        else if ((c == 'c' && picture[i + 1] == 'r') || (c == 'd' && picture[i + 1] == 'b')) {
            negative |= cob_to_upper(byte) == cob_to_upper(c);
            at++;
            i++;
        }
    }
    cob_decimal_from_text(out, digits, count, 0);
    out->scale = plan.scale;
    out->negative = negative && !cob_decimal_is_zero(out);
}

void cob_edit_alphanumeric(cob_field *target, const unsigned char *data, int32_t size)
{
    const char *picture = target->attr->picture;
    int32_t length = 0, next = 0;
    for (const char *p = picture; *p && length < target->size; p++) {
        char c = *p;
        if (c == 'a' || c == 'x' || c == '9')
            target->data[length++] = next < size ? data[next++] : ' ';
        else if (c == 'b')
            target->data[length++] = ' ';
        else
            target->data[length++] = (unsigned char)c;
    }
    if (length < target->size)
        cob_fill(target->data + length, ' ', (size_t)(target->size - length));
}
