/* A tokenizer written as a state machine of functions that call each other
 * in return position: sibling calls between the states, loops for each
 * state's calls to itself.  A state change every few bytes; the buffer
 * bounds the depth where the calls stay calls. */
#include <stddef.h>
#include <stdio.h>

static unsigned in_space(const unsigned char *p, size_t n, unsigned h);
static unsigned in_word(const unsigned char *p, size_t n, unsigned h);
static unsigned in_number(const unsigned char *p, size_t n, unsigned h);

static int is_digit(unsigned c)
{
    return c - '0' < 10;
}

static int is_letter(unsigned c)
{
    return (c | 32) - 'a' < 26;
}

static unsigned in_space(const unsigned char *p, size_t n, unsigned h)
{
    if (n == 0)
        return h;
    unsigned c = *p;
    if (is_digit(c))
        return in_number(p + 1, n - 1, h * 31 + (c - '0'));
    if (is_letter(c))
        return in_word(p + 1, n - 1, h * 31 + c);
    return in_space(p + 1, n - 1, h + 1);
}

static unsigned in_word(const unsigned char *p, size_t n, unsigned h)
{
    if (n == 0)
        return h ^ 1;
    unsigned c = *p;
    if (is_letter(c) || is_digit(c))
        return in_word(p + 1, n - 1, (h ^ c) * 3);
    return in_space(p + 1, n - 1, h * 7 + 1);
}

static unsigned in_number(const unsigned char *p, size_t n, unsigned h)
{
    if (n == 0)
        return h ^ 2;
    unsigned c = *p;
    if (is_digit(c))
        return in_number(p + 1, n - 1, h * 10 + (c - '0'));
    if (is_letter(c))
        return in_word(p + 1, n - 1, h * 31 + c);
    return in_space(p + 1, n - 1, h * 5 + 3);
}

static unsigned char text[1 << 14];

int main(void)
{
    static const char sample[] = "int x1 = (Alpha + beta_7) * 42; { y = z / 3; }\n\tif (k != 0) Run(q);\n";
    for (size_t i = 0; i < sizeof(text); i++)
        text[i] = (unsigned char)sample[(i * 7 + i / 13) % (sizeof(sample) - 1)];
    unsigned h = 0;
    for (int rep = 0; rep < 4000; rep++)
        h ^= in_space(text + (rep & 7), sizeof(text) - 8, 0) + (unsigned)rep;
    printf("states %u\n", h);
    return 0;
}
