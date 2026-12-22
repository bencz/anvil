#include <stddef.h>
#include <stdint.h>

static uint32_t in_space(const uint8_t *p, size_t n, uint32_t h);
static uint32_t in_word(const uint8_t *p, size_t n, uint32_t h);
static uint32_t in_number(const uint8_t *p, size_t n, uint32_t h);

static int is_digit(uint32_t c)
{
    return c - '0' < 10;
}

static int is_letter(uint32_t c)
{
    return (c | 32) - 'a' < 26;
}

static uint32_t in_space(const uint8_t *p, size_t n, uint32_t h)
{
    if (n == 0)
        return h;
    uint32_t c = *p;
    if (is_digit(c))
        return in_number(p + 1, n - 1, h * 31 + (c - '0'));
    if (is_letter(c))
        return in_word(p + 1, n - 1, h * 31 + c);
    return in_space(p + 1, n - 1, h + 1);
}

static uint32_t in_word(const uint8_t *p, size_t n, uint32_t h)
{
    if (n == 0)
        return h ^ 1;
    uint32_t c = *p;
    if (is_letter(c) || is_digit(c))
        return in_word(p + 1, n - 1, (h ^ c) * 3);
    return in_space(p + 1, n - 1, h * 7 + 1);
}

static uint32_t in_number(const uint8_t *p, size_t n, uint32_t h)
{
    if (n == 0)
        return h ^ 2;
    uint32_t c = *p;
    if (is_digit(c))
        return in_number(p + 1, n - 1, h * 10 + (c - '0'));
    if (is_letter(c))
        return in_word(p + 1, n - 1, h * 31 + c);
    return in_space(p + 1, n - 1, h * 5 + 3);
}

uint32_t kstates(const uint8_t *s, size_t n)
{
    return in_space(s, n, 0);
}
