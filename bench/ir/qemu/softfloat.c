/* IEEE 754 single and double arithmetic, compares and conversions in
 * integer registers (libgcc's soft-float routines and ABI), for runs on
 * CPUs without an FPU.  Round to nearest even; a NaN result is the first
 * NaN operand made quiet, or the default NaN (all ones but the sign). */
typedef unsigned long long u64;
typedef long long i64;
typedef unsigned u32;
typedef int i32;

typedef struct {
    int frac;   /* fraction bits */
    int bias;
    int max;    /* the all-ones exponent */
} fmt_t;

static const fmt_t single_fmt = {23, 127, 255};
static const fmt_t double_fmt = {52, 1023, 2047};

enum { ZERO, FINITE, INF, NAN_VALUE };

/* A value: class, sign, and for a finite one m / 2^62 * 2^e with bit 62
 * of m set. */
typedef struct {
    int cls;
    int sign;
    int e;
    u64 m;
} unpacked_t;

static u64 shift_right_sticky(u64 m, int n)
{
    if (n <= 0)
        return m;
    if (n >= 64)
        return m != 0;
    return (m >> n) | ((m << (64 - n)) != 0);
}

static u64 sign_bit(const fmt_t *f)
{
    return 1ULL << (f->frac + (f->frac == 23 ? 8 : 11));
}

static u64 default_nan(const fmt_t *f)
{
    return sign_bit(f) - 1;
}

static u64 quiet(const fmt_t *f, u64 bits)
{
    return bits | (1ULL << (f->frac - 1));
}

static unpacked_t unpack(const fmt_t *f, u64 bits)
{
    unpacked_t u;
    int exp_bits = f->frac == 23 ? 8 : 11;
    u64 fraction = bits & ((1ULL << f->frac) - 1);
    int biased = (int)((bits >> f->frac) & (u64)f->max);
    u.sign = (int)((bits >> (f->frac + exp_bits)) & 1);
    u.e = 0;
    u.m = 0;
    if (biased == f->max) {
        u.cls = fraction ? NAN_VALUE : INF;
        return u;
    }
    if (biased == 0 && fraction == 0) {
        u.cls = ZERO;
        return u;
    }
    u.cls = FINITE;
    if (biased == 0) {
        u.e = 1 - f->bias;
        u.m = fraction << (62 - f->frac);
        while (!(u.m >> 62)) {
            u.m <<= 1;
            u.e--;
        }
    } else {
        u.e = biased - f->bias;
        u.m = (fraction | (1ULL << f->frac)) << (62 - f->frac);
    }
    return u;
}

static u64 pack_special(const fmt_t *f, int sign, int cls)
{
    u64 s = sign ? sign_bit(f) : 0;
    if (cls == ZERO)
        return s;
    return s | ((u64)f->max << f->frac);
}

/* m / 2^62 * 2^e (m nonzero, any leading bit) rounded to the format. */
static u64 round_pack(const fmt_t *f, int sign, int e, u64 m)
{
    u64 s = sign ? sign_bit(f) : 0;
    if (m >> 63) {
        m = shift_right_sticky(m, 1);
        e++;
    }
    while (!(m >> 62)) {
        m <<= 1;
        e--;
    }
    int biased = e + f->bias;
    if (biased >= f->max)
        return s | ((u64)f->max << f->frac);
    if (biased <= 0) {
        m = shift_right_sticky(m, 1 - biased);
        biased = 0;
    }
    int drop = 62 - f->frac;
    u64 q = m >> drop, rest = m & ((1ULL << drop) - 1), half = 1ULL << (drop - 1);
    if (rest > half || (rest == half && (q & 1)))
        q++;
    /* A carry out of the fraction raises the exponent (to infinity at the
     * top); a subnormal rounding up to 2^frac becomes the smallest normal. */
    if (biased == 0)
        return s | q;
    return s | ((((u64)(biased - 1)) << f->frac) + q);
}

static u64 add_bits(const fmt_t *f, u64 a, u64 b)
{
    unpacked_t x = unpack(f, a), y = unpack(f, b);
    if (x.cls == NAN_VALUE)
        return quiet(f, a);
    if (y.cls == NAN_VALUE)
        return quiet(f, b);
    if (x.cls == INF || y.cls == INF) {
        if (x.cls == INF && y.cls == INF && x.sign != y.sign)
            return default_nan(f);
        return x.cls == INF ? a : b;
    }
    if (x.cls == ZERO && y.cls == ZERO)
        return pack_special(f, x.sign && y.sign, ZERO);
    if (x.cls == ZERO)
        return b;
    if (y.cls == ZERO)
        return a;
    if (x.e < y.e || (x.e == y.e && x.m < y.m)) {
        unpacked_t t = x;
        x = y;
        y = t;
    }
    u64 ym = shift_right_sticky(y.m, x.e - y.e);
    if (x.sign == y.sign)
        return round_pack(f, x.sign, x.e, x.m + ym);
    u64 m = x.m - ym;
    if (!m)
        return 0;
    return round_pack(f, x.sign, x.e, m);
}

/* The 128-bit product of two 64-bit values, in 32-bit pieces. */
static void mul_128(u64 a, u64 b, u64 *hi, u64 *lo)
{
    u64 a0 = (u32)a, a1 = a >> 32, b0 = (u32)b, b1 = b >> 32;
    u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    u64 mid = (p00 >> 32) + (u32)p01 + (u32)p10;
    *lo = (mid << 32) | (u32)p00;
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

static u64 mul_bits(const fmt_t *f, u64 a, u64 b)
{
    unpacked_t x = unpack(f, a), y = unpack(f, b);
    int sign = x.sign ^ y.sign;
    if (x.cls == NAN_VALUE)
        return quiet(f, a);
    if (y.cls == NAN_VALUE)
        return quiet(f, b);
    if ((x.cls == INF && y.cls == ZERO) || (x.cls == ZERO && y.cls == INF))
        return default_nan(f);
    if (x.cls == INF || y.cls == INF)
        return pack_special(f, sign, INF);
    if (x.cls == ZERO || y.cls == ZERO)
        return pack_special(f, sign, ZERO);
    u64 hi, lo;
    mul_128(x.m, y.m, &hi, &lo);
    /* The product / 2^124: its bits from 62 up, the rest sticky. */
    u64 m = (hi << 2) | (lo >> 62) | ((lo & ((1ULL << 62) - 1)) != 0);
    return round_pack(f, sign, x.e + y.e, m);
}

static u64 div_bits(const fmt_t *f, u64 a, u64 b)
{
    unpacked_t x = unpack(f, a), y = unpack(f, b);
    int sign = x.sign ^ y.sign;
    if (x.cls == NAN_VALUE)
        return quiet(f, a);
    if (y.cls == NAN_VALUE)
        return quiet(f, b);
    if ((x.cls == INF && y.cls == INF) || (x.cls == ZERO && y.cls == ZERO))
        return default_nan(f);
    if (x.cls == INF || y.cls == ZERO)
        return pack_special(f, sign, INF);
    if (x.cls == ZERO || y.cls == INF)
        return pack_special(f, sign, ZERO);
    /* q = floor(x.m / y.m * 2^63), one bit at a time. */
    u64 rem = x.m, q = 0;
    for (int i = 0; i < 64; i++) {
        q <<= 1;
        if (rem >= y.m) {
            rem -= y.m;
            q |= 1;
        }
        rem <<= 1;
    }
    return round_pack(f, sign, x.e - y.e - 1, q | (rem != 0));
}

/* -1, 0 or 1; 2 when unordered. */
static int compare_bits(const fmt_t *f, u64 a, u64 b)
{
    unpacked_t x = unpack(f, a), y = unpack(f, b);
    if (x.cls == NAN_VALUE || y.cls == NAN_VALUE)
        return 2;
    if (x.cls == ZERO && y.cls == ZERO)
        return 0;
    u64 magnitude = sign_bit(f) - 1;
    i64 ka = x.sign ? -(i64)(a & magnitude) : (i64)(a & magnitude);
    i64 kb = y.sign ? -(i64)(b & magnitude) : (i64)(b & magnitude);
    return ka < kb ? -1 : ka > kb;
}

static u64 from_int(const fmt_t *f, int negative, u64 magnitude)
{
    if (!magnitude)
        return 0;
    return round_pack(f, negative, 62, magnitude);
}

/* Truncation toward zero, saturated at the destination's range. */
static u64 to_int(const fmt_t *f, u64 bits, int is_unsigned, int width)
{
    unpacked_t x = unpack(f, bits);
    u64 top = is_unsigned ? (width == 64 ? ~0ULL : (1ULL << width) - 1) : (1ULL << (width - 1)) - 1;
    if (x.cls == NAN_VALUE)
        return top;
    if (x.cls == ZERO || (x.cls == FINITE && x.e < 0))
        return 0;
    if (x.sign && is_unsigned)
        return 0;
    if (x.cls == INF || x.e >= width)
        return x.sign ? ~top : top;
    u64 magnitude = x.e <= 62 ? x.m >> (62 - x.e) : x.m << (x.e - 62);
    if (!is_unsigned && magnitude > top + (u64)x.sign)
        return x.sign ? ~top : top;
    if (is_unsigned && magnitude > top)
        return top;
    return x.sign ? 0 - magnitude : magnitude;
}

static u64 convert(const fmt_t *from, const fmt_t *to, u64 bits)
{
    unpacked_t x = unpack(from, bits);
    if (x.cls == NAN_VALUE) {
        u64 fraction = bits & ((1ULL << from->frac) - 1);
        fraction = to->frac > from->frac ? fraction << (to->frac - from->frac) : fraction >> (from->frac - to->frac);
        return quiet(to, pack_special(to, x.sign, INF) | fraction);
    }
    if (x.cls != FINITE)
        return pack_special(to, x.sign, x.cls);
    return round_pack(to, x.sign, x.e, x.m);
}

typedef union {
    float f;
    u32 u;
} sbits;
typedef union {
    double d;
    u64 u;
} dbits;

static u32 fs(float v)
{
    sbits b;
    b.f = v;
    return b.u;
}
static float sf(u64 v)
{
    sbits b;
    b.u = (u32)v;
    return b.f;
}
static u64 fd(double v)
{
    dbits b;
    b.d = v;
    return b.u;
}
static double df(u64 v)
{
    dbits b;
    b.u = v;
    return b.d;
}

float __addsf3(float a, float b) { return sf(add_bits(&single_fmt, fs(a), fs(b))); }
float __subsf3(float a, float b) { return sf(add_bits(&single_fmt, fs(a), fs(b) ^ 0x80000000u)); }
float __mulsf3(float a, float b) { return sf(mul_bits(&single_fmt, fs(a), fs(b))); }
float __divsf3(float a, float b) { return sf(div_bits(&single_fmt, fs(a), fs(b))); }
float __negsf2(float a) { return sf(fs(a) ^ 0x80000000u); }
double __adddf3(double a, double b) { return df(add_bits(&double_fmt, fd(a), fd(b))); }
double __subdf3(double a, double b) { return df(add_bits(&double_fmt, fd(a), fd(b) ^ (1ULL << 63))); }
double __muldf3(double a, double b) { return df(mul_bits(&double_fmt, fd(a), fd(b))); }
double __divdf3(double a, double b) { return df(div_bits(&double_fmt, fd(a), fd(b))); }
double __negdf2(double a) { return df(fd(a) ^ (1ULL << 63)); }

static int eq_result(int c) { return c != 0; }
static int lt_result(int c) { return c == 2 ? 1 : c; }
static int gt_result(int c) { return c == 2 ? -1 : c; }

int __eqsf2(float a, float b) { return eq_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __nesf2(float a, float b) { return eq_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __ltsf2(float a, float b) { return lt_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __lesf2(float a, float b) { return lt_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __gtsf2(float a, float b) { return gt_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __gesf2(float a, float b) { return gt_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __cmpsf2(float a, float b) { return lt_result(compare_bits(&single_fmt, fs(a), fs(b))); }
int __unordsf2(float a, float b) { return compare_bits(&single_fmt, fs(a), fs(b)) == 2; }
int __eqdf2(double a, double b) { return eq_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __nedf2(double a, double b) { return eq_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __ltdf2(double a, double b) { return lt_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __ledf2(double a, double b) { return lt_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __gtdf2(double a, double b) { return gt_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __gedf2(double a, double b) { return gt_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __cmpdf2(double a, double b) { return lt_result(compare_bits(&double_fmt, fd(a), fd(b))); }
int __unorddf2(double a, double b) { return compare_bits(&double_fmt, fd(a), fd(b)) == 2; }

float __floatsisf(i32 v) { return sf(from_int(&single_fmt, v < 0, v < 0 ? 0 - (u64)(i64)v : (u64)v)); }
float __floatunsisf(u32 v) { return sf(from_int(&single_fmt, 0, v)); }
float __floatdisf(i64 v) { return sf(from_int(&single_fmt, v < 0, v < 0 ? 0 - (u64)v : (u64)v)); }
float __floatundisf(u64 v) { return sf(from_int(&single_fmt, 0, v)); }
double __floatsidf(i32 v) { return df(from_int(&double_fmt, v < 0, v < 0 ? 0 - (u64)(i64)v : (u64)v)); }
double __floatunsidf(u32 v) { return df(from_int(&double_fmt, 0, v)); }
double __floatdidf(i64 v) { return df(from_int(&double_fmt, v < 0, v < 0 ? 0 - (u64)v : (u64)v)); }
double __floatundidf(u64 v) { return df(from_int(&double_fmt, 0, v)); }
i32 __fixsfsi(float a) { return (i32)to_int(&single_fmt, fs(a), 0, 32); }
u32 __fixunssfsi(float a) { return (u32)to_int(&single_fmt, fs(a), 1, 32); }
i64 __fixsfdi(float a) { return (i64)to_int(&single_fmt, fs(a), 0, 64); }
u64 __fixunssfdi(float a) { return to_int(&single_fmt, fs(a), 1, 64); }
i32 __fixdfsi(double a) { return (i32)to_int(&double_fmt, fd(a), 0, 32); }
u32 __fixunsdfsi(double a) { return (u32)to_int(&double_fmt, fd(a), 1, 32); }
i64 __fixdfdi(double a) { return (i64)to_int(&double_fmt, fd(a), 0, 64); }
u64 __fixunsdfdi(double a) { return to_int(&double_fmt, fd(a), 1, 64); }
double __extendsfdf2(float a) { return df(convert(&single_fmt, &double_fmt, fs(a))); }
float __truncdfsf2(double a) { return sf(convert(&double_fmt, &single_fmt, fd(a))); }
