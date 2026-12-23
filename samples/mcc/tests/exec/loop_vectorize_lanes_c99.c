#include <stdio.h>
#include <string.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

static void compare_signed(int *d, const int *a, const int *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] < b[i] ? a[i] : (a[i] >= b[i] + 3 ? b[i] : a[i] - b[i]);
}

static void compare_unsigned(u32 *d, const u32 *a, const u32 *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] > b[i] ? a[i] - b[i] : (a[i] != b[i] ? b[i] : 7u);
}

static void compare_bytes(u8 *d, const u8 *a, const u8 *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] <= b[i] ? (u8)(a[i] ^ b[i]) : (u8)(a[i] - b[i]);
}

static void compare_halves(short *d, const short *a, const short *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] > b[i] ? (short)(a[i] >> 3) : (short)(b[i] << 2);
}

static void compare_quads(long long *d, const long long *a, const long long *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] <= b[i] ? a[i] * 3 : b[i] - a[i];
}

static void quotients(u32 *d, const u32 *a, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] / 7u + a[i] % 10u;
}

static void rotate(u32 *d, const u32 *a, int k, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = (a[i] << k) | (a[i] >> (32 - k));
}

static void lane_shifts(u64 *d, const u64 *a, const u64 *s, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = (a[i] >> (s[i] & 63)) ^ (a[i] << (s[i] & 7));
}

static void fp_lanes(double *d, const double *a, const double *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] < b[i] ? a[i] : b[i];
    for (int i = 0; i < n; i++)
        d[i] = d[i] * a[i] - b[i] / 4.0;
}

static void fp_unordered(double *d, const double *a, const double *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = !(a[i] >= b[i]) ? b[i] : a[i];
}

static void quad_min(long long *d, const long long *a, const long long *b, int n)
{
    for (int i = 0; i < n; i++)
        d[i] = a[i] < b[i] ? a[i] : b[i];
}

static double scale(double x)
{
    return x * 0.5 + 1.0;
}

/* Doubles live across calls while vector loops run: the vector registers
 * that are FPRs must not lose them. */
static double mixed(double *d, const double *a, const double *b, int n)
{
    double s0 = 1.5, s1 = 2.5, s2 = 3.5, s3 = 4.5;
    for (int r = 0; r < 4; r++) {
        for (int i = 0; i < n; i++)
            d[i] = a[i] * b[i] + s0;
        s0 = scale(s0) + s1;
        s1 = scale(s1) - s2;
        s2 = scale(s2) * s3;
        s3 = scale(s3) + d[r];
    }
    return s0 + s1 + s2 + s3;
}

/* A frame past 4095 bytes: vector accesses take a 12-bit displacement. */
static u32 far_frame(const u32 *a, int n)
{
    u32 pad[1100];
    u32 local[64];
    memset(pad, 0, sizeof(pad));
    for (int i = 0; i < n; i++)
        local[i] = a[i] * 3u + pad[i];
    u32 sum = 0;
    for (int i = 0; i < n; i++)
        sum += local[i] ^ (u32)i;
    return sum + pad[1099];
}

/* Unknown to the optimizer, so no call is folded into main's constants. */
static volatile int mixed_count = 36;

static int ia[64], ib[64], ic[64];
static u32 ua[64], ub[64], uc[64];
static u8 ba[96], bb[96], bc[96];
static short ha[80], hb[80], hc[80];
static long long qa[40], qb[40], qc[40];
static u64 xa[40], xs[40], xc[40];
static double da[40], db[40], dc[40];

int main(void)
{
    for (int i = 0; i < 64; i++) {
        ia[i] = i * 37 - 900;
        ib[i] = 400 - i * 29;
        ua[i] = 0x9e3779b9u * (u32)i;
        ub[i] = 0x7f4a7c15u ^ (u32)(i * 977);
    }
    for (int i = 0; i < 96; i++) {
        ba[i] = (u8)(i * 13 + 5);
        bb[i] = (u8)(250 - i * 7);
    }
    for (int i = 0; i < 80; i++) {
        ha[i] = (short)(i * 811 - 30000);
        hb[i] = (short)(20000 - i * 503);
    }
    for (int i = 0; i < 40; i++) {
        qa[i] = (long long)i * 0x123456789LL - 0x2000000000LL;
        qb[i] = 0x1000000000LL - (long long)i * 0x98765432LL;
        xa[i] = 0xfedcba9876543210ull * (u64)(i + 1);
        xs[i] = (u64)(i * 11);
        da[i] = (double)i * 0.75 - 9.0;
        db[i] = 12.0 - (double)i * 0.5;
        dc[i] = 1.0 + (double)i / 8.0;
    }
    da[5] = db[5];
    da[7] = 0.0 / 0.0;
    db[9] = 0.0 / 0.0;

    compare_signed(ic, ia, ib, 61);
    compare_unsigned(uc, ua, ub, 63);
    compare_bytes(bc, ba, bb, 93);
    compare_halves(hc, ha, hb, 77);
    compare_quads(qc, qa, qb, 37);
    long long sum = 0;
    for (int i = 0; i < 64; i++)
        sum = sum * 31 + ic[i] + (long long)uc[i];
    for (int i = 0; i < 96; i++)
        sum = sum * 7 + bc[i];
    for (int i = 0; i < 80; i++)
        sum = sum * 5 + hc[i];
    for (int i = 0; i < 40; i++)
        sum ^= qc[i] + i;
    printf("compares %lld\n", sum);

    quotients(uc, ua, 62);
    u64 acc = 0;
    for (int i = 0; i < 64; i++)
        acc = acc * 33 + uc[i];
    printf("quotients %llu\n", acc);
    rotate(uc, ua, 13, 60);
    for (int i = 0; i < 64; i++)
        acc = acc * 33 + uc[i];
    printf("rotate %llu\n", acc);
    lane_shifts(xc, xa, xs, 39);
    for (int i = 0; i < 40; i++)
        acc = acc * 3 + xc[i];
    printf("shifts %llu\n", acc);

    /* Lanes 7 and 9 hold a NaN, whose sign the printed text would show. */
    fp_lanes(dc, da, db, 38);
    for (int i = 0; i < 40; i++)
        if (i != 7 && i != 9)
            printf("%d %.6f\n", i, dc[i]);
    fp_unordered(dc, da, db, 39);
    for (int i = 0; i < 40; i++)
        if (i != 7 && i != 9)
            printf("%d %.6f\n", i, dc[i]);
    quad_min(qc, qa, qb, 37);
    sum = 0;
    for (int i = 0; i < 40; i++)
        sum = sum * 3 + qc[i];
    printf("quad_min %lld\n", sum);

    for (int i = 0; i < 40; i++)
        dc[i] = 1.0 + (double)i / 8.0;
    printf("mixed %.6f\n", mixed(dc, da, db, mixed_count));
    printf("far %u\n", far_frame(ua, 57));
    return 0;
}
