/* Unary -, + and ~ promote char and short operands to int first, also in
 * constant expressions (a negative narrow constant sign-extends); ! tests
 * its operand at the operand's own width. */
#include <stdint.h>
#include <stdio.h>

int complement_uchar(unsigned char b) { return ~b; }
int complement_schar(signed char b) { return ~b; }
int complement_ushort(unsigned short b) { return ~b; }
int negate_short(short b) { return -b; }
int negate_uchar(unsigned char b) { return -b; }
int negate_ushort(unsigned short b) { return -b; }
int plus_char(char b) { return +b; }
int plus_ushort(unsigned short b) { return +b; }
unsigned complement_shift(unsigned char b) { return (unsigned)~b >> 4; }
long negate_widened(short b) { return -b; }
short narrow_abs(short b) { return (short)(b < 0 ? -b : b); }
signed char narrow_abs8(signed char b) { return (signed char)(b < 0 ? -b : b); }
int sizes(unsigned char b) { return (int)(sizeof(~b) + sizeof(-b) + sizeof(+b)); }
static const int constants[] = {-((int8_t)255u), -((int8_t)200u), ~((int8_t)255u), +((int16_t)40000u), (uint16_t)(-((int8_t)255u)), -((int16_t)65535u),
                                !0x100000000LL, !(0x100000000LL - 0x100000000LL)};

int main(void)
{
    static const int inputs[] = {0, 1, 2, 0x7f, 0x80, 0x81, 0xff, 0x7fff, 0x8000, 0xffff, -1, -128, -32768};
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
        int v = inputs[i];
        int results[] = {complement_uchar((unsigned char)v), complement_schar((signed char)v), complement_ushort((unsigned short)v),
                         negate_short((short)v),           negate_uchar((unsigned char)v),     negate_ushort((unsigned short)v),
                         plus_char((char)v),               plus_ushort((unsigned short)v),     (int)complement_shift((unsigned char)v),
                         (int)negate_widened((short)v),    narrow_abs((short)v),               narrow_abs8((signed char)v),
                         sizes((unsigned char)v)};
        for (unsigned r = 0; r < sizeof(results) / sizeof(results[0]); r++)
            hash = (hash ^ (uint32_t)results[r]) * 16777619u;
    }
    for (unsigned c = 0; c < sizeof(constants) / sizeof(constants[0]); c++)
        hash = (hash ^ (uint32_t)constants[c]) * 16777619u;
    printf("%08x\n", hash);
    return 0;
}
