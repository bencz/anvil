#include <stdio.h>

/* Unsigned orders against each width's maximum and zero, from registers
 * and from memory: x > max is never true and x <= max always, whatever the
 * compare's constant becomes (x > c is x >= c + 1 only below the maximum). */
typedef unsigned long long u64;

static int gt_max64(const u64 *p) { return *p > 0xffffffffffffffffull; }
static int le_max64(const u64 *p) { return *p <= 0xffffffffffffffffull; }
static int gt_max64_value(u64 x) { return x > 0xffffffffffffffffull; }
static int le_max64_value(u64 x) { return x <= 0xffffffffffffffffull; }
static int gt_below64(const u64 *p) { return *p > 0xfffffffffffffffeull; }
static int le_below64(u64 x) { return x <= 0xfffffffffffffffeull; }
static int gt_max32(const unsigned *p) { return *p > 0xffffffffu; }
static int le_max32(unsigned x) { return x <= 0xffffffffu; }
static int gt_max16(const unsigned short *p) { return *p > (unsigned short)0xffff; }
static int gt_max8(const unsigned char *p) { return *p > (unsigned char)0xff; }
static int gt_zero64(const u64 *p) { return *p > 0; }
static int le_zero64(u64 x) { return x <= 0; }

int main(void)
{
    static const u64 values[] = {0, 1, 2, 0x7fffffffffffffffull, 0x8000000000000000ull, 0xfffffffffffffffeull, 0xffffffffffffffffull};
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        u64 v = values[i];
        unsigned w = (unsigned)v;
        unsigned short h = (unsigned short)v;
        unsigned char b = (unsigned char)v;
        printf("%u: %d %d %d %d %d %d %d %d %d %d %d %d\n", i, gt_max64(&v), le_max64(&v), gt_max64_value(v), le_max64_value(v), gt_below64(&v),
               le_below64(v), gt_max32(&w), le_max32(w), gt_max16(&h), gt_max8(&b), gt_zero64(&v), le_zero64(v));
    }
    return 0;
}
