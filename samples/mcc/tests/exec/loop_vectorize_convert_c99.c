#include <stdio.h>

/* Lane conversions, widths and minimum/maximum: at O3 the vector loop
 * widens and narrows lanes (sxtl/uzp1, pmovsx/packus, vupkhs/vpku), converts
 * between integers and floating point, negates FP lanes, takes integer
 * minimums and maximums, and must give the scalar loop's results for every length. */
typedef unsigned char u8;
typedef signed char i8;
typedef unsigned short u16;
typedef short i16;

enum { N = 203 };

static i8 bytes[N];
static u8 ubytes[N];
static u16 halves[N];
static int words[N], other[N], out_words[N];
static long long longs[N];
static unsigned uwords[N];
static float singles[N], out_singles[N];
static double doubles[N], out_doubles[N];
static i8 out_bytes[N];
static u8 out_ubytes[N];
static i16 out_halves[N];
static long long out_longs[N];
static unsigned out_uwords[N];

static unsigned long long hash;

static void mix(unsigned long long value)
{
    hash = (hash ^ value) * 1099511628211ULL;
}

static void hash_outputs(int n);

static void widen(int n)
{
    for (int i = 0; i < n; i++)
        out_words[i] = bytes[i] * 3 + halves[i];
    for (int i = 0; i < n; i++)
        out_longs[i] = (long long)words[i] - ubytes[i];
}

static void narrow(int n)
{
    for (int i = 0; i < n; i++)
        out_bytes[i] = (i8)(words[i] >> 3);
    for (int i = 0; i < n; i++)
        out_halves[i] = (i16)(longs[i] + words[i]);
    for (int i = 0; i < n; i++)
        out_ubytes[i] = (u8)(halves[i] ^ 0x5a);
}

static void convert(int n)
{
    for (int i = 0; i < n; i++)
        out_singles[i] = (float)words[i] * 0.5f;
    for (int i = 0; i < n; i++)
        out_words[i] = (int)(singles[i] * 3.0f);
    for (int i = 0; i < n; i++)
        out_doubles[i] = singles[i] + (double)words[i];
    for (int i = 0; i < n; i++)
        out_singles[i] = (float)(doubles[i] * 0.25);
    for (int i = 0; i < n; i++)
        out_words[i] = (int)doubles[i];
    for (int i = 0; i < n; i++)
        out_singles[i] = (float)uwords[i];
    for (int i = 0; i < n; i++)
        out_doubles[i] = (double)bytes[i];
    hash_outputs(n);
    for (int i = 0; i < n; i++)
        out_uwords[i] = (unsigned)(singles[i] * singles[i]);
    for (int i = 0; i < n; i++)
        out_singles[i] = (float)longs[i];
    for (int i = 0; i < n; i++)
        out_doubles[i] = (double)longs[i];
    for (int i = 0; i < n; i++)
        out_longs[i] = (long long)singles[i];
    hash_outputs(n);
    for (int i = 0; i < n; i++)
        out_doubles[i] = (double)uwords[i];
    for (int i = 0; i < n; i++)
        out_uwords[i] = (unsigned)(doubles[i] * doubles[i]);
}

/* Elements of two sizes in one buffer (char may alias anything): the
 * streams move apart every iteration, so the vector loop runs only when
 * their whole ranges are apart. */
static void widen_into(i16 *wide, const u8 *bytes_in, int n)
{
    for (int i = 0; i < n; i++)
        wide[i] = (i16)(bytes_in[i] + 1);
}

static void (*volatile widen_alias)(i16 *, const u8 *, int) = widen_into;

static void aliasing(int n)
{
    static union {
        u8 bytes[4 * N];
        i16 halves[2 * N];
    } buffer;
    int offsets[] = {0, 1, 40, 2 * N};
    for (unsigned at = 0; at < sizeof(offsets) / sizeof(offsets[0]); at++) {
        for (int i = 0; i < 4 * N; i++)
            buffer.bytes[i] = (u8)(i * 7 + 3);
        widen_alias(buffer.halves, buffer.bytes + offsets[at], n);
        for (int i = 0; i < 4 * N; i++)
            mix(buffer.bytes[i]);
    }
}

/* Narrow min/max reductions, compared promoted. */
static void reductions(int n)
{
    i8 most = -128;
    u8 least = 255;
    for (int i = 0; i < n; i++)
        most = bytes[i] > most ? bytes[i] : most;
    for (int i = 0; i < n; i++)
        least = ubytes[i] < least ? ubytes[i] : least;
    mix((u8)most);
    mix(least);
}

static void sign(int n)
{
    for (int i = 0; i < n; i++)
        out_singles[i] = -(singles[i] * 0.5f);
    for (int i = 0; i < n; i++)
        out_doubles[i] = -doubles[i];
}

static void extremes(int n)
{
    for (int i = 0; i < n; i++)
        out_words[i] = words[i] < other[i] ? words[i] : other[i];
    for (int i = 0; i < n; i++)
        out_ubytes[i] = ubytes[i] > (u8)bytes[i] ? ubytes[i] : (u8)bytes[i];
    for (int i = 0; i < n; i++)
        out_halves[i] = (i16)(halves[i] > 1000 ? halves[i] : 1000);
}

static void hash_outputs(int n)
{
    for (int i = 0; i < n; i++) {
        mix((unsigned)out_words[i]);
        mix(out_uwords[i]);
        mix((unsigned long long)out_longs[i]);
        mix((u8)out_bytes[i]);
        mix(out_ubytes[i]);
        mix((u16)out_halves[i]);
        mix((unsigned long long)(long long)(out_singles[i] * 64.0f));
        mix((unsigned long long)(long long)(out_doubles[i] * 64.0));
    }
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        bytes[i] = (i8)(i * 37 - 100);
        ubytes[i] = (u8)(i * 53 + 7);
        halves[i] = (u16)(i * 977 + 13);
        words[i] = i * 12345 - 1000000;
        other[i] = 500000 - i * 9876;
        longs[i] = (long long)i * 123456789LL - 7000000000LL;
        uwords[i] = 4000000000u - (unsigned)i * 19000000u;
        singles[i] = (float)(i - 100) * 1.75f;
        doubles[i] = (double)(i * 3 - 250) * 0.375;
    }
    int lengths[] = {0, 1, 3, 7, 8, 15, 16, 17, 31, 33, 64, 100, N};
    for (unsigned at = 0; at < sizeof(lengths) / sizeof(lengths[0]); at++) {
        int n = lengths[at];
        widen(n);
        narrow(n);
        hash_outputs(n);
        convert(n);
        hash_outputs(n);
        sign(n);
        extremes(n);
        hash_outputs(n);
        aliasing(n);
        reductions(n);
    }
    printf("%llu\n", hash);
    return 0;
}
