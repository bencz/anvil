/* CALL by an identifier: the program named by the item's content. */
#include "cob_internal.h"

/* A name's character as its symbol has it (the compiler's program_symbol): letters in lower case, digits, '_' for
 * any other character. */
static int symbol_char(int c)
{
    c = cob_to_lower(c);
    return (c >= 'a' && c <= 'z') || cob_is_digit(c) ? c : '_';
}

int32_t cob_lookup_program(const cob_field *name, const char *const *names, int32_t count)
{
    int32_t length = name->size;
    while (length > 0 && (name->data[length - 1] == ' ' || name->data[length - 1] == '\0'))
        length--;
    int32_t start = 0;
    while (start < length && name->data[start] == ' ')
        start++;
    /* A name that starts with a digit has '_' before it. */
    bool digit_first = start < length && cob_is_digit(name->data[start]);
    for (int32_t i = 0; i < count; i++) {
        const char *candidate = names[i];
        int32_t j = 0;
        if (digit_first) {
            if (candidate[0] != '_')
                continue;
            candidate++;
        }
        while (start + j < length && candidate[j] && symbol_char(name->data[start + j]) == (unsigned char)candidate[j])
            j++;
        if (start + j == length && !candidate[j])
            return i;
    }
    return -1;
}
