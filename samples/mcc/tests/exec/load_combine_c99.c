/* Words assembled from bytes loaded one by one, in both byte orders and
 * at every misalignment (2, 4 and 8 bytes, a 16-bit value widened, an
 * indexed array, a global at an odd offset, a member at an odd offset, a
 * member's bytes mixed with the same bytes read through a byte pointer), near misses
 * that stay byte by byte (a store between the loads into the same buffer,
 * a volatile byte, a gap), and chains of shifts by constants: two one way,
 * a shift back clearing bits, arithmetic shifts of negative values, and
 * sums reaching the width, and an array index shifted left (the element
 * size scaling it further). */
#include <stdio.h>
#include <string.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

u16 le16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }
u16 be16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
u32 le16_wide(const u8 *p) { return p[0] | (u32)p[1] << 8; }
u32 le32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
u32 be32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
u32 le32_shuffled(const u8 *p) { return (u32)p[3] << 24 | p[1] << 8 | p[0] | p[2] << 16; }
u64 le64(const u8 *p)
{
    return (u64)p[0] | (u64)p[1] << 8 | (u64)p[2] << 16 | (u64)p[3] << 24 | (u64)p[4] << 32 | (u64)p[5] << 40 | (u64)p[6] << 48 | (u64)p[7] << 56;
}
u64 be64(const u8 *p)
{
    return (u64)p[0] << 56 | (u64)p[1] << 48 | (u64)p[2] << 40 | (u64)p[3] << 32 | (u64)p[4] << 24 | (u64)p[5] << 16 | (u64)p[6] << 8 | (u64)p[7];
}
u32 le32_at(const u8 *p, long i) { return p[i] | p[i + 1] << 8 | p[i + 2] << 16 | (u32)p[i + 3] << 24; }
u32 le32_int(const u8 *p, int i) { return p[i] | p[i + 1] << 8 | p[i + 2] << 16 | (u32)p[i + 3] << 24; }
u32 be32_int(const u8 *p, int i) { return (u32)p[i] << 24 | p[i + 1] << 16 | p[i + 2] << 8 | p[i + 3]; }
u32 halves_be(const u16 *h) { return (u32)h[0] << 16 | h[1]; }

u32 stored_between(u8 *p, u8 *q)
{
    u32 low = p[0] | p[1] << 8;
    q[0] = 0x5a;
    return low | p[2] << 16 | (u32)p[3] << 24;
}
u32 volatile_byte(const u8 *p) { return p[0] | p[1] << 8 | ((volatile const u8 *)p)[2] << 16 | (u32)p[3] << 24; }
u32 with_gap(const u8 *p) { return p[0] | p[1] << 8 | p[3] << 16 | (u32)p[4] << 24; }

u8 global_bytes[16] = {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xa9, 0xba, 0xcb, 0xdc, 0xed, 0xfe, 0x0f};
u32 global_le_odd(void) { return global_bytes[1] | global_bytes[2] << 8 | global_bytes[3] << 16 | (u32)global_bytes[4] << 24; }
u64 global_be_odd(void)
{
    const u8 *p = global_bytes + 5;
    return (u64)p[0] << 56 | (u64)p[1] << 48 | (u64)p[2] << 40 | (u64)p[3] << 32 | (u64)p[4] << 24 | (u64)p[5] << 16 | (u64)p[6] << 8 | (u64)p[7];
}

struct tagged {
    u8 tag;
    u8 bytes[4];
};
u32 member_le(const struct tagged *s) { return s->bytes[0] | s->bytes[1] << 8 | s->bytes[2] << 16 | (u32)s->bytes[3] << 24; }

struct wide_tagged {
    u8 tag;
    u8 bytes[12];
};
u32 member_mixed(const struct wide_tagged *s, long i)
{
    const u8 *raw = (const u8 *)s;
    return s->bytes[i] | raw[i + 2] << 8 | s->bytes[i + 2] << 16 | (u32)raw[i + 4] << 24;
}

u32 round16(u32 x) { return x >> 4 << 4; }
u32 shl_shl(u32 x) { return x << 4 << 1; }
u32 shr_shr(u32 x) { return x >> 3 >> 9; }
u32 shl_shr(u32 x) { return x << 12 >> 12; }
u32 shl_past(u32 x) { return x << 20 << 12; }
u64 shr_past(u64 x) { return x >> 40 >> 30; }
int sar_sar(int x) { return x >> 20 >> 20; }
int sar_shl(int x) { return x >> 5 << 5; }
long long sar_sar64(long long x) { return x >> 3 >> 60; }
u8 shl_shl8(u8 x) { return (u8)((u8)(x << 3) << 2); }
u16 table_at(const u16 *t, int x, int y) { return t[((x & 15) << 4) + (y & 15)]; }
u16 table_row(const u16 *t, long x) { return t[(x & 15) << 4]; }

int main(void)
{
    u8 buffer[24];
    for (int i = 0; i < 24; i++)
        buffer[i] = (u8)(0x9d * i + 0x13);
    for (int at = 0; at < 8; at++) {
        const u8 *p = buffer + at;
        printf("%d: %04x %04x %08x %08x %08x %08x %016llx %016llx %08x\n", at, le16(p), be16(p), le16_wide(p), le32(p), be32(p), le32_shuffled(p), le64(p),
               be64(p), le32_at(buffer, at));
        printf("   %08x %08x %08x %08x %08x\n", volatile_byte(p), with_gap(p), le32_at(p, 3), le32_int(buffer, at + 1), be32_int(p, 2));
    }
    u16 halves[2] = {0x1234, 0xabcd};
    printf("halves %08x\n", halves_be(halves));
    u8 shared[8];
    memcpy(shared, buffer, sizeof(shared));
    printf("stored %08x", stored_between(shared, shared + 2));
    memcpy(shared, buffer, sizeof(shared));
    printf(" %08x\n", stored_between(shared, shared + 6));
    printf("global %08x %016llx\n", global_le_odd(), global_be_odd());
    struct tagged s[2] = {{1, {0x11, 0x22, 0x33, 0x44}}, {2, {0xf1, 0xe2, 0xd3, 0xc4}}};
    printf("member %08x %08x\n", member_le(&s[0]), member_le(&s[1]));
    struct wide_tagged wide = {7, {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xa9, 0xba, 0xcb}};
    for (long i = 0; i < 9; i += 2)
        printf("mixed %ld %08x\n", i, member_mixed(&wide, i));
    static const u32 words[] = {0, 1, 0xf, 0x10, 0x7fffffff, 0x80000000u, 0xdeadbeefu, 0xffffffffu};
    for (int i = 0; i < 8; i++) {
        u32 w = words[i];
        printf("%08x: %08x %08x %08x %08x %08x %016llx %d %d %lld %02x\n", w, round16(w), shl_shl(w), shr_shr(w), shl_shr(w), shl_past(w),
               shr_past((u64)w << 32 | w), sar_sar((int)w), sar_shl((int)w), sar_sar64((long long)((u64)w << 32 | w)), shl_shl8((u8)w));
    }
    static u16 table[256];
    for (int i = 0; i < 256; i++)
        table[i] = (u16)(i * 0x9e37u);
    for (int i = 0; i < 20; i += 3) {
        printf("table %d: %04x %04x\n", i, table_at(table, i, 19 - i), table_row(table, (long)i * 7));
    }
    return 0;
}
