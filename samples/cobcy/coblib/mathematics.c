/* Double precision elementary functions without the C library: range
 * reduction to a small interval, then a series. */
#include "numeric.h"

const double cob_math_pi = 3.14159265358979323846;

static const double ln2_high = 6.93147180369123816490e-01;
static const double ln2_low = 1.90821492927058770002e-10;
static const double ln2 = 0.69314718055994530942;

double cob_math_ldexp(double x, int exponent)
{
    while (exponent > 0) {
        int step = exponent > 60 ? 60 : exponent;
        x *= (double)((uint64_t)1 << step);
        exponent -= step;
    }
    while (exponent < 0) {
        int step = -exponent > 60 ? 60 : -exponent;
        x /= (double)((uint64_t)1 << step);
        exponent += step;
    }
    return x;
}

double cob_math_frexp(double x, int *exponent)
{
    *exponent = 0;
    if (x == 0 || x - x != 0)
        return x;
    double magnitude = x < 0 ? -x : x;
    while (magnitude >= 0x1p60) {
        magnitude *= 0x1p-60;
        *exponent += 60;
    }
    while (magnitude < 0x1p-60) {
        magnitude *= 0x1p60;
        *exponent -= 60;
    }
    while (magnitude >= 1) {
        magnitude *= 0.5;
        (*exponent)++;
    }
    while (magnitude < 0.5) {
        magnitude *= 2;
        (*exponent)--;
    }
    return x < 0 ? -magnitude : magnitude;
}

double cob_math_sqrt(double x)
{
    if (x <= 0 || x - x != 0)
        return x == 0 || x - x != 0 ? x : 0.0 / 0.0;
    int exponent;
    double mantissa = cob_math_frexp(x, &exponent);
    if (exponent & 1) {
        mantissa *= 2;
        exponent--;
    }
    double root = 0.5 + 0.5 * mantissa;
    for (int i = 0; i < 6; i++)
        root = 0.5 * (root + mantissa / root);
    return cob_math_ldexp(root, exponent / 2);
}

/* e^x: x = k ln 2 + r with |r| <= ln 2 / 2, e^r by its Taylor series. */
double cob_math_exp(double x)
{
    if (x != x)
        return x;
    if (x > 709.8)
        return 1.0 / 0.0;
    if (x < -745.2)
        return 0;
    double k = x / ln2;
    int n = (int)(k < 0 ? k - 0.5 : k + 0.5);
    double r = (x - n * ln2_high) - n * ln2_low;
    /* e^r - 1 = r (1 + r/2 (1 + r/3 (...))), then one rounding adding 1. */
    double tail = 0;
    for (int i = 24; i >= 1; i--)
        tail = r / i * (1 + tail);
    return cob_math_ldexp(1 + tail, n);
}

/* ln x: x = m 2^e with m in [sqrt(1/2), sqrt(2)), ln m = 2 atanh((m-1)/(m+1)). */
double cob_math_log(double x)
{
    if (x < 0 || x != x)
        return 0.0 / 0.0;
    if (x == 0)
        return -1.0 / 0.0;
    if (x - x != 0)
        return x;
    int exponent;
    double m = cob_math_frexp(x, &exponent);
    if (m < 0.70710678118654752440) {
        m *= 2;
        exponent--;
    }
    double s = (m - 1) / (m + 1);
    double s2 = s * s, term = s, sum = 0;
    for (int i = 1; i < 60; i += 2) {
        sum += term / i;
        term *= s2;
        if (term < 1e-20 && term > -1e-20)
            break;
    }
    return 2 * sum + exponent * ln2_high + exponent * ln2_low;
}

/* sin and cos of r with |r| <= pi/4. */
static double sin_series(double r)
{
    double r2 = r * r, term = r, sum = r;
    for (int i = 1; i < 15; i++) {
        term *= -r2 / ((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

static double cos_series(double r)
{
    double r2 = r * r, term = 1, sum = 1;
    for (int i = 1; i < 15; i++) {
        term *= -r2 / ((2 * i - 1) * (2 * i));
        sum += term;
    }
    return sum;
}

/* The bits of 2/pi after the point, 32 to a word: those Payne and Hanek's reduction multiplies a double by. */
static const uint32_t two_over_pi[] = {
    0xA2F9836E, 0x4E441529, 0xFC2757D1, 0xF534DDC0, 0xDB629599, 0x3C439041, 0xFE5163AB, 0xDEBBC561, 0xB7246E3A, 0x424DD2E0,
    0x06492EEA, 0x09D1921C, 0xFE1DEB1C, 0xB129A73E, 0xE88235F5, 0x2EBB4484, 0xE99C7026, 0xB45F7E41, 0x3991D639, 0x835339F4,
    0x9C845F8B, 0xBDF9283B, 0x1FF897FF, 0xDE05980F, 0xEF2F118B, 0x5A0A6D1F, 0x6D367ECF, 0x27CB09B7, 0x4F463F66, 0x9E5FEA2D,
    0x7527BAC7, 0xEBE5F17B, 0x3D0739F7, 0x8A5292EA, 0x6BFB5FB1, 0x1F8D5D08, 0x56033046, 0xFC7B6BAB, 0xF0CFBC20, 0x9AF4361D,
};

enum {
    /* The bits of 2/pi a reduction takes: the two of the quotient mod 4, 64 of its fraction, and a margin. */
    REDUCE_WORDS = 6,
    REDUCE_BITS = 32 * REDUCE_WORDS,
    FRACTION_BITS = 64,
    /* A quotient below this is the Cody and Waite reduction's: n * half_pi_1 (33 bits) is exact. */
    CODY_WAITE_LIMIT = 1 << 20
};

/* x - k pi/2 and k mod 4 for any finite x (Payne and Hanek): x = m 2^e, and of m 2^e 2/pi only the bits from 2^1 down
 * count, so m is multiplied by the bits of 2/pi from 2^(e-1) on (from the point when e is below 2). */
static double reduce_large(double x, int *quadrant)
{
    uint64_t bits;
    cob_copy(&bits, &x, sizeof bits);
    bool negative = bits >> 63;
    int32_t e = (int32_t)((bits >> 52) & 0x7FF) - 1075;
    uint64_t m = (bits & ((UINT64_C(1) << 52) - 1)) | (UINT64_C(1) << 52);
    int32_t first = e - 1 > 1 ? e - 1 : 1;
    uint32_t t[REDUCE_WORDS] = { 0 };
    for (int32_t i = 0; i < REDUCE_BITS; i++) {
        int32_t at = first + i - 1;
        uint32_t bit = (two_over_pi[at / 32] >> (31 - at % 32)) & 1;
        t[REDUCE_WORDS - 1 - i / 32] |= bit << (31 - i % 32);
    }
    uint32_t product[REDUCE_WORDS + 2] = { 0 };
    const uint32_t halves[2] = { (uint32_t)m, (uint32_t)(m >> 32) };
    for (int a = 0; a < 2; a++) {
        uint64_t carry = 0;
        for (int b = 0; b < REDUCE_WORDS; b++) {
            uint64_t sum = (uint64_t)halves[a] * t[b] + product[a + b] + carry;
            product[a + b] = (uint32_t)sum;
            carry = sum >> 32;
        }
        product[a + REDUCE_WORDS] = (uint32_t)carry;
    }
    int32_t point = first + REDUCE_BITS - 1 - e;
    int q = (int)(((product[point / 32] >> (point % 32)) & 1) | ((product[(point + 1) / 32] >> ((point + 1) % 32)) & 1) << 1);
    uint64_t fraction = 0;
    for (int32_t i = point - 1; i >= point - FRACTION_BITS; i--)
        fraction = fraction << 1 | ((product[i / 32] >> (i % 32)) & 1);
    bool past_half = fraction >> 63;
    if (past_half)
        q = (q + 1) & 3;
    double magnitude = (double)(int64_t)((past_half ? 0 - fraction : fraction) >> 1) * 0x1p-63 * (cob_math_pi / 2);
    double r = past_half ? -magnitude : magnitude;
    *quadrant = negative ? (4 - q) & 3 : q;
    return negative ? -r : r;
}

/* x - k pi/2 with pi/2 in three parts (Cody and Waite), and k mod 4. */
static double reduce_quadrant(double x, int *quadrant)
{
    static const double half_pi_1 = 1.57079632673412561417e+00;
    static const double half_pi_2 = 6.07710050650619224932e-11;
    static const double half_pi_3 = 2.02226624879595063154e-21;
    double k = x / (cob_math_pi / 2);
    if (k >= CODY_WAITE_LIMIT || k <= -CODY_WAITE_LIMIT)
        return reduce_large(x, quadrant);
    double n = (double)(int64_t)(k < 0 ? k - 0.5 : k + 0.5);
    *quadrant = (int)((int64_t)n & 3);
    return ((x - n * half_pi_1) - n * half_pi_2) - n * half_pi_3;
}

double cob_math_sin(double x)
{
    if (x - x != 0)
        return 0.0 / 0.0;
    int quadrant;
    double r = reduce_quadrant(x, &quadrant);
    switch (quadrant) {
    case 0:
        return sin_series(r);
    case 1:
        return cos_series(r);
    case 2:
        return -sin_series(r);
    default:
        return -cos_series(r);
    }
}

double cob_math_cos(double x)
{
    if (x - x != 0)
        return 0.0 / 0.0;
    int quadrant;
    double r = reduce_quadrant(x, &quadrant);
    switch (quadrant) {
    case 0:
        return cos_series(r);
    case 1:
        return -sin_series(r);
    case 2:
        return -cos_series(r);
    default:
        return sin_series(r);
    }
}

/* atan x: 1/x past 1, then twice atan x = 2 atan(x / (1 + sqrt(1 + x^2)))
 * to bring x under 0.27, then the series. */
double cob_math_atan(double x)
{
    if (x != x)
        return x;
    bool negative = x < 0;
    double a = negative ? -x : x;
    bool inverted = a > 1;
    if (inverted)
        a = 1 / a;
    double factor = 1;
    for (int i = 0; i < 2; i++) {
        a = a / (1 + cob_math_sqrt(1 + a * a));
        factor *= 2;
    }
    double a2 = a * a, term = a, sum = 0;
    for (int i = 1; i < 80; i += 2) {
        sum += term / i;
        term *= -a2;
        if (term < 1e-20 && term > -1e-20)
            break;
    }
    double result = factor * sum;
    if (inverted)
        result = cob_math_pi / 2 - result;
    return negative ? -result : result;
}

/* An integer exponent of a double power at most this large: repeated squaring (past it, exp and log, as precise). */
enum { POWER_BY_SQUARING_MAX = 1024 };

double cob_math_pow(double x, double y)
{
    if (y == 0)
        return 1;
    if (x == 0)
        return y > 0 ? 0 : 1.0 / 0.0;
    if (y >= -POWER_BY_SQUARING_MAX && y <= POWER_BY_SQUARING_MAX && y == (double)(int64_t)y) {
        int64_t n = (int64_t)y;
        uint64_t count = n < 0 ? (uint64_t)-n : (uint64_t)n;
        double base = x, result = 1;
        while (count) {
            if (count & 1)
                result *= base;
            base *= base;
            count >>= 1;
        }
        return n < 0 ? 1 / result : result;
    }
    /* Past 2^53 a double is an even integer. */
    bool wide = y >= COB_TWO_TO_53 || y <= -COB_TWO_TO_53;
    if (x < 0 && !wide && y != (double)(int64_t)y)
        return 0.0 / 0.0;
    double magnitude = cob_math_exp(y * cob_math_log(x < 0 ? -x : x));
    /* A negative base to an integer power: the sign by the exponent's parity. */
    return x < 0 && !wide && ((int64_t)y & 1) ? -magnitude : magnitude;
}
