/* Character classes as C's && and || write them (two ranges each, the
 * letters' one bit apart), and masks of shifted and multiplied fields. */
#include <stdio.h>

static unsigned char text[1 << 20];

static unsigned words(const unsigned char *s, unsigned long n)
{
    unsigned h = 0;
    for (unsigned long i = 0; i < n; i++) {
        unsigned c = s[i];
        unsigned k;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            k = 1;
        else if (c >= '0' && c <= '9')
            k = 2;
        else
            k = 3;
        h = h * 31 + k + (((c >> 4) & 15) << 4) + (((c & 0x7ffff) * 0x12345678u) & 0xfffff);
    }
    return h;
}

int main(void)
{
    static const char sample[] = "int x1 = (Alpha + beta_7) * 42; { y = z / 3; }\n\tif (k != 0) Run(q);\n";
    for (unsigned i = 0; i < sizeof(text); i++)
        text[i] = (unsigned char)sample[(i * 7 + i / 13) % (sizeof(sample) - 1)];
    unsigned h = 0;
    for (int rep = 0; rep < 120; rep++)
        h = h * 3 + words(text, sizeof(text)) + (unsigned)rep;
    printf("words %u\n", h);
    return 0;
}
