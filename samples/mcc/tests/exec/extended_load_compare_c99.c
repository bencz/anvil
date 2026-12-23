#include <stdio.h>

/* A narrow load widened by C's promotion, then compared with a constant:
 * the compare may read the storage at its own width when every stored
 * value compares alike.  Every byte value is compared with constants at
 * the edges of both byte ranges and beyond them, in every order, as int
 * and as unsigned, with the constant on either side; halfwords and words
 * at their edges, and the compares through an index and in a branch. */
#define ORDERS(T, N, C)                                                                         \
    static int N##_lt(const T *p) { return *p < C; }                                            \
    static int N##_le(const T *p) { return *p <= C; }                                           \
    static int N##_gt(const T *p) { return *p > C; }                                            \
    static int N##_ge(const T *p) { return *p >= C; }                                           \
    static int N##_eq(const T *p) { return *p == C; }                                           \
    static int N##_ne(const T *p) { return *p != C; }                                           \
    static int N##_ult(const T *p) { return (unsigned)*p < (unsigned)(C); }                     \
    static int N##_ugt(const T *p) { return (unsigned)*p > (unsigned)(C); }                     \
    static int N##_left(const T *p) { return C < *p; }                                          \
    static int N##_uleft(const T *p) { return (unsigned)(C) >= (unsigned)*p; }                   \
    static unsigned N##_mask(const T *p)                                                        \
    {                                                                                           \
        return (unsigned)N##_lt(p) | (unsigned)N##_le(p) << 1 | (unsigned)N##_gt(p) << 2 |      \
               (unsigned)N##_ge(p) << 3 | (unsigned)N##_eq(p) << 4 | (unsigned)N##_ne(p) << 5 | \
               (unsigned)N##_ult(p) << 6 | (unsigned)N##_ugt(p) << 7 |                          \
               (unsigned)N##_left(p) << 8 | (unsigned)N##_uleft(p) << 9;                        \
    }

#define BYTE_CONSTANTS(X)                                                                       \
    X(m129, -129) X(m128, -128) X(m6, -6) X(m1, -1) X(z, 0) X(p1, 1) X(p5, 5) X(p127, 127)      \
    X(p128, 128) X(p200, 200) X(p254, 254) X(p255, 255) X(p256, 256) X(p300, 300)

#define UNSIGNED_BYTE(N, C) ORDERS(unsigned char, ub_##N, C)
#define SIGNED_BYTE(N, C) ORDERS(signed char, sb_##N, C)
BYTE_CONSTANTS(UNSIGNED_BYTE)
BYTE_CONSTANTS(SIGNED_BYTE)

#define HALF_CONSTANTS(X) X(m32769, -32769) X(m32768, -32768) X(m3, -3) X(z, 0) X(p32767, 32767) X(p32768, 32768) X(p60000, 60000) X(p65535, 65535) X(p65536, 65536)
#define UNSIGNED_HALF(N, C) ORDERS(unsigned short, uh_##N, C)
#define SIGNED_HALF(N, C) ORDERS(short, sh_##N, C)
HALF_CONSTANTS(UNSIGNED_HALF)
HALF_CONSTANTS(SIGNED_HALF)

static int u32_lt_60000(const unsigned *p) { return (unsigned long long)*p < 60000ull; }
static int s32_lt_minus3(const int *p) { return (long long)*p < -3ll; }
static int u32_ult_wide(const unsigned *p) { return (unsigned long long)*p < 0xffffffffffffffffull; }
static int u32_gt_max(const unsigned *p) { return (unsigned long long)*p > 0xffffffffull; }
static int s8_nonzero(const signed char *p, int i) { return p[i] != 0; }
static int s16_lt_minus3(const short *p, int i) { return p[i] < -3; }

static int branch_u8(const unsigned char *p)
{
    if (*p >= 250)
        return 7;
    return 9;
}

static int branch_s8(const signed char *p)
{
    if (*p <= -128)
        return 3;
    return 5;
}

/* A rolling hash of each value's results, so one line per constant. */
static unsigned mix(unsigned hash, unsigned bits)
{
    return hash * 31u + bits;
}

typedef unsigned (*byte_mask_t)(const unsigned char *);
typedef unsigned (*signed_byte_mask_t)(const signed char *);
typedef unsigned (*half_mask_t)(const unsigned short *);
typedef unsigned (*signed_half_mask_t)(const short *);

#define CONSTANT(N, C) C,
#define UB_MASK(N, C) ub_##N##_mask,
#define SB_MASK(N, C) sb_##N##_mask,
#define UH_MASK(N, C) uh_##N##_mask,
#define SH_MASK(N, C) sh_##N##_mask,
static const int byte_constants[] = {BYTE_CONSTANTS(CONSTANT)};
static const byte_mask_t ub_masks[] = {BYTE_CONSTANTS(UB_MASK)};
static const signed_byte_mask_t sb_masks[] = {BYTE_CONSTANTS(SB_MASK)};
static const int half_constants[] = {HALF_CONSTANTS(CONSTANT)};
static const half_mask_t uh_masks[] = {HALF_CONSTANTS(UH_MASK)};
static const signed_half_mask_t sh_masks[] = {HALF_CONSTANTS(SH_MASK)};

int main(void)
{
    for (unsigned c = 0; c < sizeof(byte_constants) / sizeof(byte_constants[0]); c++) {
        unsigned u_hash = 0, s_hash = 0;
        for (int v = 0; v < 256; v++) {
            unsigned char u = (unsigned char)v;
            signed char s = (signed char)u;
            u_hash = mix(u_hash, ub_masks[c](&u));
            s_hash = mix(s_hash, sb_masks[c](&s));
        }
        printf("byte %d: %08x %08x\n", byte_constants[c], u_hash, s_hash);
    }
    static const int halves[] = {0, 1, 2, 3, 4, 127, 128, 255, 256, 32766, 32767, 32768, 32769, 59999, 60000, 60001, 65532, 65533, 65534, 65535};
    for (unsigned c = 0; c < sizeof(half_constants) / sizeof(half_constants[0]); c++) {
        unsigned u_hash = 0, s_hash = 0;
        for (unsigned i = 0; i < sizeof(halves) / sizeof(halves[0]); i++) {
            unsigned short u = (unsigned short)halves[i];
            short s = (short)u;
            u_hash = mix(u_hash, uh_masks[c](&u));
            s_hash = mix(s_hash, sh_masks[c](&s));
        }
        printf("half %d: %08x %08x\n", half_constants[c], u_hash, s_hash);
    }
    static const unsigned words[] = {0, 2, 59999, 60000, 60001, 0x7fffffffu, 0x80000000u, 0xfffffffcu, 0xfffffffdu, 0xffffffffu};
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        unsigned u = words[i];
        int s = (int)words[i];
        printf("w%u: %d %d %d %d\n", i, u32_lt_60000(&u), s32_lt_minus3(&s), u32_ult_wide(&u), u32_gt_max(&u));
    }
    for (int v = 0; v < 256; v += 17) {
        unsigned char u = (unsigned char)v;
        signed char pair[2] = {0, (signed char)u};
        short halves[2] = {1, (short)(v * 257 - 32768)};
        printf("b%d: %d %d %d %d\n", v, s8_nonzero(pair, 1), s16_lt_minus3(halves, 1), branch_u8(&u), branch_s8(&pair[1]));
    }
    return 0;
}
