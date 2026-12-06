/* Values spilled where many are live keep registers in the loops after
 * that read or update them: copies on the edges into and out of each loop,
 * nested loops, a loop left by break, a loop skipped entirely, values read
 * again after the loops, and a value one loop writes and the next only
 * reads, read again after both. */
#include <stdio.h>

static unsigned (*volatile mix_ptr)(unsigned, unsigned);

static unsigned mix(unsigned a, unsigned b)
{
    return a * 31u + b;
}

static unsigned pressure(const unsigned *in, int n, int skip)
{
    unsigned a = in[0], b = in[1], c = in[2], d = in[3], e = in[4], f = in[5], g = in[6], h = in[7];
    unsigned i0 = in[8], i1 = in[9], i2 = in[10], i3 = in[11], i4 = in[12], i5 = in[13];
    unsigned j0 = in[14], j1 = in[15], j2 = in[16], j3 = in[17], j4 = in[18], j5 = in[19], j6 = in[20], j7 = in[21];
    /* Everything live at once: the call keeps them across it. */
    unsigned head = mix_ptr(a ^ b ^ c ^ d, e + f + g + h + i0 + i1 + i2 + i3 + i4 + i5);
    head = mix_ptr(head, j0 ^ j1 ^ j2 ^ j3 ^ j4 ^ j5 ^ j6 ^ j7);
    unsigned total = head;
    for (int k = 0; k < n; k++)
        total += a * (unsigned)k + b + (i0 ^ (unsigned)k) + i1 + (i2 & (unsigned)k) + j0 * j1 + (j2 ^ j3);
    for (int k = 0; k < n; k++) {
        c = c * 3u + (unsigned)k;
        for (int j = 0; j < 4; j++)
            d += c ^ (unsigned)j;
        if (d > 1000000000u)
            break;
    }
    for (int k = 0; k < skip; k++)
        e += f;
    unsigned w = 0;
    while (w < 50u) {
        g = g * 5u + i3;
        j4 += i4 ^ g;
        w += h % 7u + 1u;
    }
    return total ^ a ^ b ^ c ^ d ^ e ^ f ^ g ^ h ^ i0 ^ i1 ^ i2 ^ i3 ^ i4 ^ i5 ^ w ^ j0 ^ j1 ^ j2 ^ j3 ^ j4 ^ j5 ^ j6 ^ j7;
}

/* Fewer values: the pressure of a target with fewer registers. */
static unsigned narrow(const unsigned *in, int n)
{
    unsigned a = in[0], b = in[1], c = in[2], d = in[3], e = in[4], f = in[5], g = in[6], h = in[7];
    unsigned head = mix_ptr(a ^ b ^ c ^ d, e + f + g + h);
    for (int k = 0; k < n; k++)
        head += a * (unsigned)k + b;
    for (int k = 0; k < n; k++) {
        c = c * 3u + (unsigned)k;
        d += c ^ e;
    }
    return head ^ a ^ b ^ c ^ d ^ e ^ f ^ g ^ h;
}

static unsigned handed_on(const unsigned *in, unsigned n, int m)
{
    unsigned a = in[0], b = in[1], c = in[2], d = in[3], e = in[4], f = in[5], g = in[6], h = in[7], x = in[8] % 1000u;
    unsigned head = mix_ptr(a ^ b ^ c ^ d, e + f + g + h + x);
    unsigned s = 0;
    do {
        x = x * 3u + 1u + (a & 7u);
    } while (x < n);
    do {
        s += x ^ b;
    } while (--m > 0);
    return head ^ s ^ x ^ a ^ b ^ c ^ d ^ e ^ f ^ g ^ h;
}

int main(void)
{
    mix_ptr = mix;
    unsigned values[22];
    for (int i = 0; i < 22; i++)
        values[i] = (unsigned)(i * 2654435761u);
    printf("%u %u %u\n", pressure(values, 40, 0), pressure(values, 0, 3), pressure(values, 7, 9));
    printf("%u %u\n", narrow(values, 25), narrow(values, 0));
    printf("%u %u\n", handed_on(values, 100000u, 9), handed_on(values, 0u, 1));
    return 0;
}
