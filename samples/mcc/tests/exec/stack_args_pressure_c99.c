/* Arguments passed on the stack (every one on i386, those past the register
 * arguments elsewhere) read in loops under register pressure, across calls,
 * beside a variable-length array (the stack pointer moves) and through
 * selects fed by compares.  Calls go through volatile pointers, so each
 * function runs as compiled on its own. */
#include <stdio.h>

static unsigned mix(unsigned h, unsigned v)
{
    return h * 31u + v;
}

static unsigned encode(const unsigned char *s, unsigned long n, unsigned char *out, unsigned base, unsigned salt, int a6,
                                                 int a7, int a8, int a9, int a10)
{
    unsigned h = salt;
    for (unsigned long i = 0; i < n; i++) {
        int b = s[i];
        int hi = b / 16, lo = b % 16;
        out[2 * i] = (unsigned char)(hi + (hi > 9 ? 'a' - 10 : '0'));
        out[2 * i + 1] = (unsigned char)(lo + (lo > 9 ? 'a' - 10 : '0'));
        h = mix(h, (unsigned)(hi ^ (b >> 2))) + base;
        h ^= (unsigned)(i & 1 ? a6 + a8 : a7 - a9) + (unsigned)a10;
    }
    return h;
}

static unsigned call_mix(unsigned h, unsigned v)
{
    return mix(h, v) ^ (h >> 7);
}

static unsigned (*volatile call_mix_ptr)(unsigned, unsigned) = call_mix;

static unsigned long across_calls(long a1, long a2, long a3, long a4, long a5, long a6, long a7, long a8, long a9, long a10, long a11)
{
    unsigned long total = 0;
    for (long i = 0; i < a1; i++) {
        total += call_mix_ptr((unsigned)total, (unsigned)(a9 + i));
        total ^= (unsigned long)(a10 > i ? a11 : a2);
        total += (unsigned long)(a3 * a4 - a5 + a6 * a7 - a8);
    }
    return total + (unsigned long)(a9 + a10 + a11);
}

static int with_vla(int n, int a2, int a3, int a4, int a5, int a6, int a7, int a8, int a9, int a10)
{
    int buffer[n + 1];
    for (int i = 0; i <= n; i++)
        buffer[i] = i * a10 + (i > a9 ? a8 : a7);
    int sum = 0;
    for (int i = 0; i <= n; i++)
        sum += buffer[i] * (i & 1 ? a2 + a4 : a3 - a5) + a6;
    return sum;
}

static unsigned (*volatile encode_ptr)(const unsigned char *, unsigned long, unsigned char *, unsigned, unsigned, int, int, int, int, int) = encode;
static unsigned long (*volatile across_calls_ptr)(long, long, long, long, long, long, long, long, long, long, long) = across_calls;
static int (*volatile with_vla_ptr)(int, int, int, int, int, int, int, int, int, int) = with_vla;

int main(void)
{
    unsigned char text[64], out[128];
    for (int i = 0; i < 64; i++)
        text[i] = (unsigned char)(i * 37 + 5);
    unsigned h = encode_ptr(text, 64, out, 7u, 0x9e3779b9u, 3, 5, 11, 13, 17);
    unsigned digits = 0;
    for (int i = 0; i < 128; i++)
        digits = digits * 31u + out[i];
    printf("encode %u %u %c%c\n", h, digits, out[0], out[127]);
    printf("calls %lu\n", across_calls_ptr(40, 2, 3, 5, 7, 11, 13, 17, 19, 23, 29));
    printf("vla %d %d\n", with_vla_ptr(9, 2, 3, 5, 7, 11, 13, 17, 4, 23), with_vla_ptr(0, 1, 1, 1, 1, 1, 1, 1, 1, 1));
    return 0;
}
