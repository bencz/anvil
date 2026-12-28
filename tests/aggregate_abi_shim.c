/* Platform-compiler side of the aggregate and narrow-integer ABI
 * conformance test: calls the ANVIL-generated functions from
 * tests/aggregate_abi_codegen.c and provides the C functions they
 * call.  Freestanding-friendly: only an exit status reports the result,
 * so it also runs without a C library. */
struct pair { long a; double b; };
struct small { signed char a, b, c; };
struct big { long a, b, c; };
struct hfa { float x, y, z; };
union num { float f[2]; double d; };
/* One floating member through a union, at any depth. */
union fu { float f; };
struct wu { union fu u; };
union du { double d; };
union fu anvil_make_fu(float v);
struct wu anvil_make_wu(float v);
union du anvil_make_du(double v);
long anvil_call_unions(void);
union fu c_make_fu(float v) { union fu u = { v * 2 }; return u; }
struct wu c_make_wu(float v) { struct wu w = { { v * 3 } }; return w; }
union du c_make_du(double v) { union du u = { v * 4 }; return u; }

double anvil_sum_pair(struct pair p);
struct pair anvil_make_pair(long seed);
long anvil_press_small(long, long, long, long, long, struct small s, long t);
long anvil_big_roundtrip(struct big b, long seed);
struct hfa anvil_make_hfa(float v);
double anvil_hfa_dot(struct hfa a, struct hfa b);
double anvil_union_double(union num u);
union num anvil_make_union(float a, float b);
long anvil_mixed(double d, long a, float f, long b);
long anvil_spill(long, long, long, long, long, long, long, long, long, double, struct small);
long anvil_call_c(void);
/* Over-aligned members: padding the ABI passes in no register. */
struct tpad { _Alignas(16) char c; };
struct fpad { _Alignas(16) float f; };
struct dpad { _Alignas(16) double d; };
long anvil_take_tpad(long x, struct tpad t, double d, long y);
long anvil_take_fpad(struct fpad f, long y);
long anvil_take_dpad(struct dpad d, long y);
struct fpad anvil_make_fpad(float v);
long anvil_call_pads(void);
long c_take_tpad(long x, struct tpad t, double d, long y) { return x + 10 * t.c + 100 * (long)d + 1000 * y; }
struct dpad c_make_dpad(double v) { struct dpad d = { v }; return d; }
long c_take_dpad(struct dpad d, long y) { return (long)(d.d * 4) + 100 * y; }
/* One register class exhausted while the other has room; unnamed
 * over-aligned aggregates. */
struct dd { double a, b; };
struct d2 { _Alignas(16) double d[2]; };
long anvil_exhaust(long, long, long, long, long, long, long, struct dd, struct fpad);
long anvil_call_exhaust(void);
long anvil_va_pads(long n, ...);
long anvil_call_va_pads(void);
long c_exhaust(long a1, long a2, long a3, long a4, long a5, long a6, long a7, struct dd p, struct fpad f)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return a1 + 2 * a7 + (long)(p.a * 10 + p.b * 100) + (long)(f.f * 1000);
}
long anvil_va_after(long n, ...);
long anvil_call_va_after(void);
struct hf4 { float f[4]; };
long anvil_split(double, double, double, double, double, double, double, double, double, double, double, double, struct hf4, long);
long anvil_call_split(void);
long c_va_after(long n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    long sum = 0;
    for (long i = 0; i < 8; i++)
        sum += __builtin_va_arg(ap, long) * (i + 1);
    struct d2 d = __builtin_va_arg(ap, struct d2);
    long y = __builtin_va_arg(ap, long);
    long z = __builtin_va_arg(ap, long);
    __builtin_va_end(ap);
    return sum + (long)(d.d[0] * 100 + d.d[1] * 1000) + 10000 * y + 100000 * z;
}
long c_split(double x1, double x2, double x3, double x4, double x5, double x6, double x7, double x8, double x9, double x10, double x11, double x12,
             struct hf4 h, long z)
{
    (void)x2; (void)x3; (void)x4; (void)x5; (void)x6; (void)x7; (void)x8; (void)x9; (void)x10; (void)x11;
    return (long)(x1 + x12) + (long)(h.f[0] * 10 + h.f[1] * 100 + h.f[2] * 1000 + h.f[3] * 10000) + 100000 * z;
}
long c_va_pads(long n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    struct tpad t = __builtin_va_arg(ap, struct tpad);
    struct fpad f = __builtin_va_arg(ap, struct fpad);
    struct d2 d = __builtin_va_arg(ap, struct d2);
    long y = __builtin_va_arg(ap, long);
    __builtin_va_end(ap);
    return t.c + (long)(f.f * 10) + (long)(d.d[0] * 100 + d.d[1] * 1000) + 10000 * y;
}

/* Ordinary records as unnamed arguments, in registers and past them. */
struct one_int { int i; };
struct one_float { float f; };
long anvil_va_records(long n, ...);
long anvil_call_va_records(void);
long c_va_records(long n, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    struct one_int i = __builtin_va_arg(ap, struct one_int);
    struct one_float f = __builtin_va_arg(ap, struct one_float);
    struct big b = __builtin_va_arg(ap, struct big);
    long sum = i.i + (long)(f.f * 10) + 100 * (b.a + 3 * b.b + 7 * b.c);
    for (long k = 0; k < 6; k++)
        sum += __builtin_va_arg(ap, long) * (k + 1) * 1000;
    struct one_int j = __builtin_va_arg(ap, struct one_int);
    long y = __builtin_va_arg(ap, long);
    __builtin_va_end(ap);
    return sum + 1000000 * j.i + 10000000 * y;
}

long c_sum_big(struct big b) { return b.a + 10 * b.b + 100 * b.c; }
struct big c_make_big(long seed) { struct big b = { seed, seed + 1, seed + 2 }; return b; }
long c_mixed(double d, long a, float f, long b) { return a + 100 * b + 10000 * (long)d + 1000000 * (long)f; }
long c_spill(long a1, long a2, long a3, long a4, long a5, long a6, long a7, long a8, long a9,
             double d, struct small s)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    return a1 + 10 * a8 + 100 * a9 + 1000 * (long)d + s.a + 7 * s.b + 13 * s.c;
}
struct hfa c_make_hfa(float v) { struct hfa h = { v, v * 2, v * 3 }; return h; }
double c_hfa_sum(struct hfa h) { return h.x + h.y + h.z; }
struct pair c_make_pair(long seed) { struct pair p = { seed, seed * 0.5 }; return p; }

long anvil_narrow_params(signed char a, unsigned char b, short c, unsigned short d, int e, unsigned f);
signed char anvil_narrow_s8(long x);
unsigned char anvil_narrow_u8(long x);
short anvil_narrow_s16(long x);
unsigned short anvil_narrow_u16(long x);
int anvil_narrow_s32(long x);
unsigned anvil_narrow_u32(long x);
long anvil_call_narrow(long x);
/* Wrapping pointer-sized arithmetic, as the ANVIL side computes. */
long c_narrow_params(signed char a, unsigned char b, short c, unsigned short d, int e, unsigned f)
{
    return (long)((unsigned long)a + 3UL * b + 5UL * (unsigned long)c + 7UL * d + 9UL * (unsigned long)e + 11UL * f);
}
signed char c_narrow_s8(long x) { return (signed char)x; }
unsigned char c_narrow_u8(long x) { return (unsigned char)x; }
short c_narrow_s16(long x) { return (short)x; }
unsigned short c_narrow_u16(long x) { return (unsigned short)x; }
int c_narrow_s32(long x) { return (int)x; }
unsigned c_narrow_u32(long x) { return (unsigned)x; }

/* Narrow arguments and results both ways, from inputs the compiler cannot
 * see: each side must extend what its ABI leaves to it and may rely on
 * what the ABI leaves to the other. */
static int narrow_abi_check(void)
{
    static volatile unsigned long inputs[] = { 0, 1, 0x7f, 0x80, 0xff, 0x100, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000UL, 0xffffffffUL,
                                               0x89abcdefUL, (unsigned long)-1, (unsigned long)-129, (unsigned long)-32769 };
    for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        long x = (long)inputs[i];
        signed char a = (signed char)x;
        unsigned char b = (unsigned char)x;
        short c = (short)x;
        unsigned short d = (unsigned short)x;
        int e = (int)x;
        unsigned f = (unsigned)x;
        long params = c_narrow_params(a, b, c, d, e, f);
        if (anvil_narrow_params(a, b, c, d, e, f) != params)
            return 21;
        if ((long)anvil_narrow_s8(x) != a || (long)anvil_narrow_u8(x) != b || (long)anvil_narrow_s16(x) != c || (long)anvil_narrow_u16(x) != d ||
            (long)anvil_narrow_s32(x) != e || (unsigned long)anvil_narrow_u32(x) != f)
            return 22;
        unsigned long results = (unsigned long)a + 3UL * b + 5UL * (unsigned long)c + 7UL * d + 9UL * (unsigned long)e + 11UL * f;
        if (anvil_call_narrow(x) != (long)((unsigned long)params + results))
            return 23;
    }
    return 0;
}

unsigned long long anvil_double_bits(double value);
double anvil_bits_double(unsigned long long bits);
unsigned anvil_float_bits(float value);
float anvil_bits_float(unsigned bits);

/* A double's and a float's image both ways, from inputs the compiler cannot
 * see: every bit of both words, signs, denormals, infinities and a quiet
 * NaN's payload (i386 passes doubles through the x87 unit, whose load
 * quiets a signaling NaN). */
static int bits_check(void)
{
    static volatile unsigned long long patterns[] = { 0, 0x8000000000000000ULL, 0x3ff0000000000000ULL, 0xc00921fb54442d18ULL,
                                                      0x7ff0000000000000ULL, 0x7ff8000000000001ULL, 0x0000000100000001ULL,
                                                      0x0123456789abcdefULL, 0xfedcba9876543210ULL, 0x000fffffffffffffULL };
    for (unsigned i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
        union { unsigned long long bits; double value; } image = { patterns[i] }, back;
        if (anvil_double_bits(image.value) != image.bits)
            return 24;
        back.value = anvil_bits_double(image.bits);
        if (back.bits != image.bits)
            return 25;
    }
    static volatile unsigned words[] = { 0, 0x80000000u, 0x00000001u, 0x807fffffu, 0x3f800000u, 0x7f800000u, 0x7fc00001u, 0x12345678u };
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        union { unsigned bits; float value; } image = { words[i] }, back;
        if (anvil_float_bits(image.value) != image.bits)
            return 26;
        back.value = anvil_bits_float(image.bits);
        if (back.bits != image.bits)
            return 27;
    }
    return 0;
}

int aggregate_abi_check(void)
{
    struct pair p = { 7, 2.5 };
    if (anvil_sum_pair(p) != 9.5) return 1;
    struct pair made = anvil_make_pair(9);
    if (made.a != 9 || made.b != 4.5) return 2;
    struct small s = { 1, -2, 3 };
    if (anvil_press_small(1, 2, 3, 4, 5, s, 6) != 1 + 10 + 100 - 2000 + 30000 + 42) return 3;
    struct big b = { 1, 2, 3 };
    if (anvil_big_roundtrip(b, 4) != 321 * 3 + (4 + 50 + 600)) return 4;
    struct hfa h = anvil_make_hfa(1.5f);
    if (h.x != 1.5f || h.y != 3.0f || h.z != 4.5f) return 5;
    struct hfa u = { 1.0f, 2.0f, 3.0f };
    if (anvil_hfa_dot(h, u) != 1.5 + 6.0 + 13.5) return 6;
    union num n;
    n.d = -3.25;
    if (anvil_union_double(n) != -3.25) return 7;
    union num m = anvil_make_union(0.5f, -1.0f);
    if (m.f[0] != 0.5f || m.f[1] != -1.0f) return 8;
    if (anvil_make_fu(1.5f).f != 3.0f || anvil_make_wu(2.5f).u.f != 7.5f || anvil_make_du(3.5).d != 14.0) return 28;
    if (anvil_call_unions() != 3 + 70 + 1400) return 29;
    if (anvil_mixed(2.0, 3, 5.0f, 7) != c_mixed(2.0, 3, 5.0f, 7)) return 9;
    if (anvil_spill(1, 2, 3, 4, 5, 6, 7, 8, 9, 4.0, s) != c_spill(1, 2, 3, 4, 5, 6, 7, 8, 9, 4.0, s)) return 10;
    if (anvil_call_c() != c_mixed(2.0, 3, 5.0f, 7) + c_spill(1, 2, 3, 4, 5, 6, 7, 8, 9, 4.0, s) + 12 + 5 + 5)
        return 11;
#if __BIGGEST_ALIGNMENT__ >= 16
    /* The generator builds these where the stack keeps 16-byte alignment. */
    struct tpad t = { 5 };
    if (anvil_take_tpad(1, t, 2.0, 3) != c_take_tpad(1, t, 2.0, 3)) return 12;
    struct fpad fp = { 1.5f };
    if (anvil_take_fpad(fp, 7) != 6 + 700) return 13;
    struct dpad dp = { 2.5 };
    if (anvil_take_dpad(dp, 7) != c_take_dpad(dp, 7)) return 14;
    if (anvil_make_fpad(2.0f).f != 6.0f) return 15;
    if (anvil_call_pads() != c_take_tpad(1, t, 2.0, 3) + c_take_dpad(c_make_dpad(2.5), 7)) return 16;
    struct dd pair_dd = { 1.5, 2.5 };
    struct fpad f35 = { 3.5f };
    long exhausted = c_exhaust(1, 2, 3, 4, 5, 6, 7, pair_dd, f35);
    if (anvil_exhaust(1, 2, 3, 4, 5, 6, 7, pair_dd, f35) != exhausted || anvil_call_exhaust() != exhausted) return 17;
    struct fpad f15 = { 1.5f };
    struct d2 d23 = { { 2.0, 3.0 } };
    long padded = c_va_pads(4, t, f15, d23, 7L);
    if (padded != 5 + 15 + 3200 + 70000 || anvil_va_pads(4, t, f15, d23, 7L) != padded || anvil_call_va_pads() != padded) return 18;
    /* 32-bit PowerPC: clang's va_arg of an unnamed aggregate past the GPRs
     * crashes (clang to clang); its caller, the SVR4 layout, still checks
     * ANVIL's va_arg. */
    long after = 204 + 3200 + 90000 + 1000000;
    if (anvil_va_after(0, 1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L, d23, 9L, 10L) != after) return 19;
#if !defined(__powerpc__) || defined(__powerpc64__)
    if (c_va_after(0, 1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L, d23, 9L, 10L) != after || anvil_call_va_after() != after) return 19;
#endif
#endif
    struct one_int oi = { 3 }, oj = { 4 };
    struct one_float of = { 1.5f };
    struct big ob = { 1, 2, 3 };
    long records = 3 + 15 + 2800 + 91000 + 4000000 + 70000000;
    if (anvil_va_records(0, oi, of, ob, 1L, 2L, 3L, 4L, 5L, 6L, oj, 7L) != records) return 21;
    /* 32-bit PowerPC: clang's va_arg of an aggregate past the GPRs crashes
     * (see va_after). */
#if !defined(__powerpc__) || defined(__powerpc64__)
    if (c_va_records(0, oi, of, ob, 1L, 2L, 3L, 4L, 5L, 6L, oj, 7L) != records || anvil_call_va_records() != records) return 21;
#endif
    struct hf4 h4 = { { 1, 2, 3, 4 } };
    long split = c_split(1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, h4, 5);
    if (split != 3 + 43210 + 500000 || anvil_split(1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, h4, 5) != split || anvil_call_split() != split) return 20;
    int narrow = narrow_abi_check();
    return narrow ? narrow : bits_check();
}

#ifdef AGGREGATE_ABI_FREESTANDING
int test_main(void) { return aggregate_abi_check(); }
#else
int main(void) { return aggregate_abi_check(); }
#endif
