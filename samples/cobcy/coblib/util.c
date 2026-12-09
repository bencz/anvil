/* Memory and characters without the C library. */
#include "cob_internal.h"

size_t cob_strlen(const char *text)
{
    size_t length = 0;
    while (text[length])
        length++;
    return length;
}

bool cob_in_set(char c, const char *set)
{
    for (; *set; set++)
        if (*set == c)
            return true;
    return false;
}

void cob_copy(void *target, const void *source, size_t size)
{
    unsigned char *out = target;
    const unsigned char *in = source;
    /* Forward unless the target starts inside the source (compared as
     * integers: the two may be unrelated objects). */
    if ((uintptr_t)out < (uintptr_t)in || (uintptr_t)out >= (uintptr_t)in + size) {
        for (size_t i = 0; i < size; i++)
            out[i] = in[i];
    } else {
        for (size_t i = size; i-- > 0;)
            out[i] = in[i];
    }
}

void cob_fill(void *target, unsigned char value, size_t size)
{
    unsigned char *out = target;
    for (size_t i = 0; i < size; i++)
        out[i] = value;
}

int cob_memcmp(const void *a, const void *b, size_t size)
{
    const unsigned char *left = a;
    const unsigned char *right = b;
    for (size_t i = 0; i < size; i++)
        if (left[i] != right[i])
            return left[i] < right[i] ? -1 : 1;
    return 0;
}

void *cob_alloc(size_t size)
{
    void *memory = cob_os_alloc(size ? size : 1);
    if (!memory)
        cob_runtime_error("out of memory");
    return memory;
}

void cob_free(void *memory)
{
    if (memory)
        cob_os_free(memory);
}

size_t cob_integer_text(int64_t value, char *out)
{
    char digits[COB_INTEGER_TEXT];
    size_t count = 0;
    size_t length = 0;
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    do {
        digits[count++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (value < 0)
        out[length++] = '-';
    while (count)
        out[length++] = digits[--count];
    return length;
}

void cob_merge_sort(uint32_t *order, uint32_t *work, uint32_t count, cob_index_compare compare, const void *context)
{
    uint32_t *from = order;
    uint32_t *to = work;
    for (uint32_t width = 1; width < count; width *= 2) {
        for (uint32_t low = 0; low < count; low += 2 * width) {
            uint32_t middle = low + width < count ? low + width : count;
            uint32_t high = middle + width < count ? middle + width : count;
            uint32_t a = low;
            uint32_t b = middle;
            for (uint32_t out = low; out < high; out++) {
                bool left = b >= high || (a < middle && compare(context, from[a], from[b]) <= 0);
                to[out] = left ? from[a++] : from[b++];
            }
        }
        uint32_t *swap = from;
        from = to;
        to = swap;
    }
    if (from != order)
        cob_copy(order, from, (size_t)count * sizeof *order);
}

size_t cob_utf8_length(unsigned char first)
{
    return first < 0x80 ? 1 : first < 0xC2 || first > 0xF4 ? 0 : first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : 2;
}

/* A byte that starts no character, a sequence cut short, an overlong form,
 * a surrogate or a code point past U+10FFFF is U+FFFD and takes one byte. */
uint32_t cob_utf8_decode(const char *text, size_t length, size_t *used)
{
    static const uint32_t least[5] = { 0, 0, 0x80, 0x800, 0x10000 };
    const unsigned char *bytes = (const unsigned char *)text;
    unsigned char first = bytes[0];
    *used = 1;
    if (first < 0x80)
        return first;
    size_t count = cob_utf8_length(first);
    if (count == 0 || count > length)
        return 0xFFFD;
    uint32_t ch = first & (0x7Fu >> count);
    for (size_t i = 1; i < count; i++) {
        if ((bytes[i] & 0xC0) != 0x80)
            return 0xFFFD;
        ch = (ch << 6) | (bytes[i] & 0x3Fu);
    }
    if (ch < least[count] || ch > 0x10FFFF || (ch >= 0xD800 && ch <= 0xDFFF))
        return 0xFFFD;
    *used = count;
    return ch;
}

size_t cob_utf8_encode(uint32_t ch, char out[4])
{
    if (ch < 0x80) {
        out[0] = (char)ch;
        return 1;
    }
    if (ch < 0x800) {
        out[0] = (char)(0xC0 | (ch >> 6));
        out[1] = (char)(0x80 | (ch & 0x3F));
        return 2;
    }
    if (ch < 0x10000) {
        out[0] = (char)(0xE0 | (ch >> 12));
        out[1] = (char)(0x80 | ((ch >> 6) & 0x3F));
        out[2] = (char)(0x80 | (ch & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (ch >> 18));
    out[1] = (char)(0x80 | ((ch >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((ch >> 6) & 0x3F));
    out[3] = (char)(0x80 | (ch & 0x3F));
    return 4;
}

bool cob_reserve(void **buffer, size_t *capacity, size_t count, size_t size, size_t kept)
{
    if (count <= *capacity)
        return true;
    if (!kept) {
        cob_os_free(*buffer);
        *buffer = NULL;
        *capacity = 0;
    }
    size_t wanted = count > 2 * *capacity ? count : 2 * *capacity;
    void *grown = cob_os_alloc(wanted * size);
    if (!grown && wanted > count) {
        wanted = count;
        grown = cob_os_alloc(wanted * size);
    }
    if (!grown)
        return false;
    if (kept) {
        cob_copy(grown, *buffer, kept);
        cob_os_free(*buffer);
    }
    *buffer = grown;
    *capacity = wanted;
    return true;
}

void cob_padded_digits(uint64_t value, int32_t width, unsigned char *out)
{
    for (int32_t i = width - 1; i >= 0; i--) {
        out[i] = (unsigned char)('0' + value % 10);
        value /= 10;
    }
}
