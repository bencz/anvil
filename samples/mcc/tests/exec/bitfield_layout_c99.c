/* Bit-field record layouts as the target's C ABI places them: each record's
 * size and alignment, and its bytes with every field set to all ones and
 * the rest zero, so where each field lies shows.  The shapes touch the
 * rules that differ between ABIs: a field crossing its type's boundary,
 * zero-width fields of several types, fields as wide as an integer type at
 * and off its alignment (named and unnamed), records nested in records,
 * unions, unnamed fields and #pragma pack. */
#include <stdio.h>
#include <string.h>

#define ALIGNOF(type) offsetof(struct { char c; type t; }, t)
#include <stddef.h>

struct a1 { int x : 16; };
struct a2 { short a : 16; char b; };
struct a3 { int x : 32; char c; };
struct a4 { char c; char : 0; char d; };
union a5 { char : 0; char c; };
struct in { unsigned a : 16, b : 16; };
struct a6 { char c; struct in s; };
struct a7 { char c; unsigned a : 4, b : 30; };
struct a8 { char c; unsigned short a : 8; char d; };
struct a9 { char c; unsigned a : 8; unsigned b : 16; char d; };
struct a10 { char c; int : 0; char d; };
struct a11 { char c; long long : 0; char d; };
struct a12 { char c; unsigned a : 3; unsigned : 0; unsigned b : 3; };
struct a13 { unsigned a : 1; unsigned : 7; unsigned char b; };
struct a14 { char c; long long a : 40; char d; };
struct a15 { char c; unsigned long long a : 64; };
union a16 { unsigned a : 20; char c; };
union a17 { int a : 16; char c; };
struct a18 { char c; short s : 9; char d; };
struct a19 { unsigned a : 7; unsigned b : 9; unsigned c : 16; unsigned d : 32; char e; };
struct a20 { char c; struct a1 inner; char d; };
#pragma pack(1)
struct a21 { char c; unsigned a : 4, b : 30; };
struct a22 { char c; int x : 16; };
#pragma pack()
struct a23 { char c; unsigned char a : 8; };
struct a24 { short s; char c : 8; int x : 16; };
/* Unnamed fields as wide as an integer type, at and off its alignment. */
struct a25 { char a; char b; short : 16; char c; };
struct a26 { char a; char b; int : 16; };
union a27 { char c; int : 16; };
struct a28 { char a, b; long long : 32; char c; };
struct a29 { char a; int : 16; };

#define SHOW(type, ...)                                                                    \
    do {                                                                                   \
        type value;                                                                        \
        memset(&value, 0, sizeof value);                                                   \
        __VA_ARGS__;                                                                       \
        const unsigned char *bytes = (const unsigned char *)&value;                       \
        printf("%-10s %2u %u:", #type, (unsigned)sizeof(type), (unsigned)ALIGNOF(type));  \
        for (size_t i = 0; i < sizeof value; i++)                                          \
            printf(" %02x", bytes[i]);                                                     \
        printf("\n");                                                                      \
    } while (0)

int main(void)
{
    SHOW(struct a1, value.x = -1);
    SHOW(struct a2, value.a = -1; value.b = 1);
    SHOW(struct a3, value.x = -1; value.c = 1);
    SHOW(struct a4, value.c = 1; value.d = 2);
    SHOW(union a5, value.c = 3);
    SHOW(struct a6, value.c = 1; value.s.a = 0xffff; value.s.b = 0x1234);
    SHOW(struct a7, value.c = 1; value.a = 0xf; value.b = 0x3fffffff);
    SHOW(struct a8, value.c = 1; value.a = 0xff; value.d = 2);
    SHOW(struct a9, value.c = 1; value.a = 0xff; value.b = 0xffff; value.d = 2);
    SHOW(struct a10, value.c = 1; value.d = 2);
    SHOW(struct a11, value.c = 1; value.d = 2);
    SHOW(struct a12, value.c = 1; value.a = 7; value.b = 7);
    SHOW(struct a13, value.a = 1; value.b = 0xff);
    SHOW(struct a14, value.c = 1; value.a = -1; value.d = 2);
    SHOW(struct a15, value.c = 1; value.a = ~0ull);
    SHOW(union a16, value.a = 0xfffff);
    SHOW(union a17, value.a = -1);
    SHOW(struct a18, value.c = 1; value.s = -1; value.d = 2);
    SHOW(struct a19, value.a = 0x7f; value.b = 0x1ff; value.c = 0xffff; value.d = 0xffffffffu; value.e = 1);
    SHOW(struct a20, value.c = 1; value.inner.x = -1; value.d = 2);
    SHOW(struct a21, value.c = 1; value.a = 0xf; value.b = 0x3fffffff);
    SHOW(struct a22, value.c = 1; value.x = -1);
    SHOW(struct a23, value.c = 1; value.a = 0xff);
    SHOW(struct a24, value.s = 1; value.c = -1; value.x = -1);
    SHOW(struct a25, value.a = 1; value.b = 2; value.c = 3);
    SHOW(struct a26, value.a = 1; value.b = 2);
    SHOW(union a27, value.c = 3);
    SHOW(struct a28, value.a = 1; value.b = 2; value.c = 3);
    SHOW(struct a29, value.a = 1);
    return 0;
}
