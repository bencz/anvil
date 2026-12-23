/* A complement folded into its AND (andn, andc, bic) must not read a
 * constant every other reader takes as an immediate: its register is
 * never written.  Here a 64-bit v & ~v splits into words, one of them a
 * constant zero, after f0 is inlined. */
#include <stdint.h>
#include <stdio.h>

volatile uint64_t gin[25] = {0x0ull, 0x1ull, 0x2ull, 0x3ull, 0x7full, 0x80ull, 0xffull, 0xffffull, 0x7fffffffull, 0x80000000ull, 0xffffffffull,
                             0x100000000ull, 0x7fffffffffffffffull, 0x8000000000000000ull, 0xffffffffffffffffull, 0xff00ff00ff00ff00ull,
                             0x123456789abcdefull, 0xfffffffeull, 0xffff00ull, 0xff5484d644bbf036ull, 0x4ed52cf1a31a379bull, 0x4ec388e81a915815ull,
                             0xabafa5083b01d68bull, 0x4260a538dda357d6ull, 0x7fa96f66d2b63f31ull};

uint64_t f0(uint64_t a, uint64_t b, uint32_t c, int32_t d, int64_t e, uint32_t g)
{
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    int64_t v12 = (int64_t)((uint64_t)g << 63);
    int64_t v17 = v12 & ~v12;
    return a * 3 + (uint64_t)v12 * 3 + (uint64_t)v17;
}

uint32_t and_not_word(uint32_t a, uint32_t b) { return (a & 0) | (b & ~a); }

int main(void)
{
    uint64_t h = 1469598103934665603ull;
    int n = 25;
    for (int x = 0; x < n; x++) {
        for (int y = 0; y < n; y += 3) {
            uint64_t r = f0(gin[x], gin[y], (uint32_t)gin[(x + y) % n], (int32_t)gin[(x * 7 + y) % n], (int64_t)gin[(y * 5 + 1) % n],
                            (uint32_t)(x * 3 + y));
            h = (h ^ r) * 1099511628211ull;
            h ^= and_not_word((uint32_t)gin[x], (uint32_t)gin[y]);
        }
    }
    printf("%016llx\n", (unsigned long long)h);
    return 0;
}
