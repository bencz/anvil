/* A pointer read by a folded operation (a complemented operand, a field
 * insert, a shifted operand, a widening product) and advanced right after
 * a load through it: an access that writes the pointer back (post-index)
 * must not run before the fold reads the old pointer. */
#include <stdint.h>
#include <stdio.h>

uint64_t complement_walk(const uint64_t *p, const uint64_t *end, uint64_t q)
{
    uint64_t s = 0;
    while (p != end) {
        uint64_t n = ~(uint64_t)(uintptr_t)p;
        uint64_t v = *p;
        s += v + (n & q);
        p++;
    }
    return s;
}

uint64_t insert_walk(const uint64_t *p, const uint64_t *end)
{
    uint64_t s = 0;
    while (p != end) {
        uint64_t t = (uint64_t)(uintptr_t)p & ~(uint64_t)0xff0;
        uint64_t v = *p;
        s = s * 3 + (v ^ (t | ((v << 4) & 0xff0)));
        p++;
    }
    return s;
}

uint64_t shift_walk(const uint64_t *p, const uint64_t *end)
{
    uint64_t s = 0;
    while (p != end) {
        uint64_t t = (uint64_t)(uintptr_t)p << 3;
        uint64_t v = *p;
        s = s * 3 + (v ^ t);
        p++;
    }
    return s;
}

int64_t widening_walk(const int32_t *p, const int32_t *end)
{
    int64_t s = 0;
    while (p != end) {
        int64_t t = (int64_t)(int32_t)(uintptr_t)p;
        int64_t v = *p;
        s += t * v;
        p++;
    }
    return s;
}

static uint64_t words[37];
static int32_t halves[41];
/* Called through these, not inlined into main's loops. */
static uint64_t (*volatile complement_call)(const uint64_t *, const uint64_t *, uint64_t) = complement_walk;
static uint64_t (*volatile insert_call)(const uint64_t *, const uint64_t *) = insert_walk;
static uint64_t (*volatile shift_call)(const uint64_t *, const uint64_t *) = shift_walk;
static int64_t (*volatile widening_call)(const int32_t *, const int32_t *) = widening_walk;

int main(void)
{
    for (unsigned i = 0; i < 37; i++)
        words[i] = 0x9e3779b97f4a7c15ull * (i + 1);
    for (unsigned i = 0; i < 41; i++)
        halves[i] = (int32_t)(i * 2654435761u) >> 3;
    /* The pointers' own bits differ from run to run: only their
     * differences from the array's address print. */
    uint64_t base = (uint64_t)(uintptr_t)words;
    uint64_t q = 0xfffffffffffffff8ull;
    uint64_t c = complement_call(words, words + 37, q);
    uint64_t c_expected = 0;
    for (unsigned i = 0; i < 37; i++)
        c_expected += words[i] + (~(base + 8 * i) & q);
    uint64_t f = insert_call(words, words + 37);
    uint64_t f_expected = 0;
    for (unsigned i = 0; i < 37; i++)
        f_expected = f_expected * 3 + (words[i] ^ (((base + 8 * i) & ~(uint64_t)0xff0) | ((words[i] << 4) & 0xff0)));
    uint64_t h = shift_call(words, words + 37);
    uint64_t h_expected = 0;
    for (unsigned i = 0; i < 37; i++)
        h_expected = h_expected * 3 + (words[i] ^ ((base + 8 * i) << 3));
    uint64_t half_base = (uint64_t)(uintptr_t)halves;
    int64_t w = widening_call(halves, halves + 41);
    int64_t w_expected = 0;
    for (unsigned i = 0; i < 41; i++)
        w_expected += (int64_t)(int32_t)(uint32_t)(half_base + 4 * i) * halves[i];
    printf("%d %d %d %d\n", c == c_expected, f == f_expected, h == h_expected, w == w_expected);
    return 0;
}
