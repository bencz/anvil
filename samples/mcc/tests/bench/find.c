/* A byte search written as a counted loop with a break (memchr's shape):
 * the count is read only by its own test, so a target with a
 * decrement-and-branch counter can count the loop in it. */
#include <stddef.h>
#include <stdio.h>

static const unsigned char *find(const unsigned char *p, size_t n, unsigned key)
{
    for (; n != 0; n--, p++)
        if (*p == key)
            return p;
    return 0;
}

static const unsigned char *(*volatile search)(const unsigned char *, size_t, unsigned) = find;

static unsigned char text[1 << 16];

int main(void)
{
    for (size_t i = 0; i < sizeof(text); i++)
        text[i] = (unsigned char)((i * 37 + i / 11) % 200);
    for (unsigned key = 200; key < 256; key++)
        text[(key * 2654435761u) % sizeof(text)] = (unsigned char)key;
    unsigned h = 0;
    for (int rep = 0; rep < 400; rep++)
        for (unsigned key = 200; key < 257; key++) {
            const unsigned char *at = search(text + (rep & 3), sizeof(text) - 4, key);
            h = h * 31 + (at ? (unsigned)(at - text) : 0xffffu);
        }
    printf("find %u\n", h);
    return 0;
}
