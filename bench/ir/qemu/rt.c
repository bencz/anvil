/* Run-time helpers (libgcc ABI) for freestanding qemu-user runs.  With
 * BENCH_SOFT_FLOAT (a CPU without an FPU) the floating conversions come
 * from softfloat.c. */
typedef long long di; typedef unsigned long long du; typedef unsigned su;
/* 32-bit multiplication and division for CPUs without them, by shifts and
 * adds (a C multiply or divide would call these). */
su __mulsi3(su a, su b) { su r = 0; while (b) { if (b & 1) r += a; a <<= 1; b >>= 1; } return r; }
static su udivmodsi(su n, su d, su *rem)
{
    su q = 0, r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= 1u << i; }
    }
    if (rem) *rem = r;
    return q;
}
su __udivsi3(su a, su b) { return udivmodsi(a, b, 0); }
su __umodsi3(su a, su b) { su r; udivmodsi(a, b, &r); return r; }
int __divsi3(int a, int b) { int neg = (a < 0) != (b < 0); su q = udivmodsi(a < 0 ? 0u - (su)a : (su)a, b < 0 ? 0u - (su)b : (su)b, 0); return neg ? (int)(0u - q) : (int)q; }
int __modsi3(int a, int b) { su r; udivmodsi(a < 0 ? 0u - (su)a : (su)a, b < 0 ? 0u - (su)b : (su)b, &r); return a < 0 ? (int)(0u - r) : (int)r; }
du __umoddi3(du a, du b);
static du udivmod(du n, du d, du *rem)
{
    du q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= 1ULL << i; }
    }
    if (rem) *rem = r;
    return q;
}
du __udivdi3(du a, du b) { return udivmod(a, b, 0); }
du __umoddi3(du a, du b) { du r; udivmod(a, b, &r); return r; }
di __divdi3(di a, di b) { int neg = (a < 0) != (b < 0); du q = udivmod(a < 0 ? 0 - (du)a : (du)a, b < 0 ? 0 - (du)b : (du)b, 0); return neg ? (di)(0 - q) : (di)q; }
di __moddi3(di a, di b) { du r; udivmod(a < 0 ? 0 - (du)a : (du)a, b < 0 ? 0 - (du)b : (du)b, &r); return a < 0 ? (di)(0 - r) : (di)r; }
di __muldi3(di a, di b)
{
    su al = (su)a, ah = (su)((du)a >> 32), bl = (su)b, bh = (su)((du)b >> 32);
    su a0 = al & 0xffff, a1 = al >> 16, b0 = bl & 0xffff, b1 = bl >> 16;
    su p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    su mid = (p00 >> 16) + (p01 & 0xffff) + (p10 & 0xffff);
    su lo = (p00 & 0xffff) | (mid << 16);
    su hi = p11 + (p01 >> 16) + (p10 >> 16) + (mid >> 16) + al * bh + ah * bl;
    return (di)(((du)hi << 32) | lo);
}
di __ashldi3(di a, int s) { return (di)((du)a << s); }
du __lshrdi3(du a, int s) { return a >> s; }
di __ashrdi3(di a, int s) { return a >> s; }
#ifndef BENCH_SOFT_FLOAT
static double u64_to_double(du v)
{
    /* Round to 53 bits with a sticky bit, then scale (exact). */
    int shift = 0;
    while ((v >> shift) >= (1ULL << 53)) shift++;
    if (shift) { du kept = v >> (shift - 1); int sticky = (v & ((1ULL << (shift - 1)) - 1)) != 0;
        du m = kept >> 1; int half = kept & 1;
        if (half && (sticky || (m & 1))) m++;
        double d = (double)(su)(m >> 32) * 4294967296.0 + (double)(su)m; while (shift--) d *= 2.0; return d; }
    return (double)(su)(v >> 32) * 4294967296.0 + (double)(su)v;
}
static float u64_to_float(du v)
{
    int shift = 0;
    while ((v >> shift) >= (1ULL << 24)) shift++;
    du m = v;
    if (shift) { du kept = v >> (shift - 1); int sticky = (v & ((1ULL << (shift - 1)) - 1)) != 0;
        m = kept >> 1; if ((kept & 1) && (sticky || (m & 1))) m++; }
    float f = (float)(su)m; while (shift-- > 0) f *= 2.0f; return f;
}
double __floatundidf(du v) { return u64_to_double(v); }
double __floatdidf(di v) { return v < 0 ? -u64_to_double(0 - (du)v) : u64_to_double((du)v); }
float __floatundisf(du v) { return u64_to_float(v); }
float __floatdisf(di v) { return v < 0 ? -u64_to_float(0 - (du)v) : u64_to_float((du)v); }
du __fixunsdfdi(double d)
{
    if (d < 1.0) return 0;
    du hi = (du)(su)(d / 4294967296.0);
    double rest = d - (double)(su)hi * 4294967296.0;
    if (rest < 0) { hi--; rest += 4294967296.0; }
    return (hi << 32) + (su)rest;
}
di __fixdfdi(double d) { return d < 0 ? (di)(0 - __fixunsdfdi(-d)) : (di)__fixunsdfdi(d); }
du __fixunssfdi(float f) { return __fixunsdfdi(f); }
di __fixsfdi(float f) { return __fixdfdi(f); }
su __fixunsdfsi(double d) { return d >= 2147483648.0 ? (su)(int)(d - 2147483648.0) ^ 0x80000000u : (su)(int)d; }
su __fixunssfsi(float f) { return __fixunsdfsi(f); }
#endif
/* Library square roots for the NaN fallback path of inline sqrt.  32-bit
 * PowerPC CPUs may lack the optional fsqrt, and the m68k models' FPUs
 * differ: Newton's iteration from a start with the exponent halved, which
 * converges in a few steps. */
#if (defined(__powerpc__) && !defined(__powerpc64__)) || defined(__m68k__)
double sqrt(double x)
{
    if (!(x > 0) || x > 1.7976931348623157e308)
        return x == 0 || x > 0 ? x : (x - x) / (x - x);
    union { double d; du u; } start = { x };
    start.u = (start.u >> 1) + (0x3ff0000000000000ull >> 1);
    double r = start.d;
    for (int step = 0; step < 6; step++)
        r = 0.5 * (r + x / r);
    return r;
}
float sqrtf(float x) { return (float)sqrt(x); }
#else
double sqrt(double x) { return __builtin_elementwise_sqrt(x); }
float sqrtf(float x) { return __builtin_elementwise_sqrt(x); }
#endif
/* Bit counts and byte swaps a compiler without the instructions calls (the
 * m68k models: GCC's references), by a nibble table and shifts that no
 * idiom recognizer turns back into these calls. */
static const unsigned char nibble_ones[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
int __popcountsi2(su x) { int n = 0; for (int i = 0; i < 8; i++) n += nibble_ones[(x >> (4 * i)) & 15]; return n; }
int __popcountdi2(du x) { return __popcountsi2((su)x) + __popcountsi2((su)(x >> 32)); }
int __clzsi2(su x) { int n = 0; for (su bit = 0x80000000u; bit && !(x & bit); bit >>= 1) n++; return n; }
int __clzdi2(du x) { return (su)(x >> 32) ? __clzsi2((su)(x >> 32)) : 32 + __clzsi2((su)x); }
int __ctzsi2(su x) { int n = 0; for (su bit = 1; bit && !(x & bit); bit <<= 1) n++; return n; }
int __ctzdi2(du x) { return (su)x ? __ctzsi2((su)x) : 32 + __ctzsi2((su)(x >> 32)); }
su __bswapsi2(su x) { return x >> 24 | (x >> 8 & 0xff00u) | (x << 8 & 0xff0000u) | x << 24; }
du __bswapdi2(du x) { return (du)__bswapsi2((su)x) << 32 | __bswapsi2((su)(x >> 32)); }
