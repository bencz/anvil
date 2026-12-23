/* memcpy, memmove, memset and memcmp at constant and run-time sizes,
 * overlapping both ways, called and through their addresses, their
 * __builtin_ forms, arguments evaluated once and converted, and copies and
 * zeroing of large objects: assigned to themselves, passed by value, unions,
 * partial initializers and volatile ones. */
#include <stdio.h>
#include <string.h>

struct big {
    long values[100];
    char tail[3];
};

struct big global_big;

static unsigned char area[600], other[600];

static unsigned checksum(const unsigned char *bytes, size_t size)
{
    unsigned sum = 0;
    for (size_t i = 0; i < size; i++)
        sum = sum * 31 + bytes[i];
    return sum;
}

static void fill_pattern(unsigned char *bytes, size_t size, unsigned seed)
{
    for (size_t i = 0; i < size; i++)
        bytes[i] = (unsigned char)(i * 7 + seed);
}

static int sign(int value)
{
    return value < 0 ? -1 : value > 0;
}

static void copy_big(struct big *to, const struct big *from)
{
    *to = *from;
}

static struct big make_big(long seed)
{
    struct big result;
    for (int i = 0; i < 100; i++)
        result.values[i] = seed * i;
    result.tail[0] = 'a';
    result.tail[1] = 'b';
    result.tail[2] = 'c';
    return result;
}

static void *(*volatile copy_routine)(void *, const void *, size_t) = memcpy;

/* At a volatile copy's unrolling limit (64 units) and past it, in words and
 * in bytes. */
struct units64 {
    long words[64];
};

struct units65 {
    long words[65];
};

struct bytes65 {
    char text[65];
};

union wide {
    long words[90];
    unsigned char bytes[90 * sizeof(long)];
};

static long sum_big(struct big value)
{
    return value.values[10] + value.values[99] + value.tail[1];
}

static void assign_through(struct big *to, struct big *from)
{
    *to = *from;
}

int main(void)
{
    static const size_t sizes[] = {0, 1, 3, 7, 8, 15, 16, 17, 31, 33, 64, 100, 255, 256, 257, 511};
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        size_t n = sizes[s];
        fill_pattern(area, sizeof area, 1);
        fill_pattern(other, sizeof other, 2);
        memcpy(other + 3, area + 5, n);
        unsigned copied = checksum(other, sizeof other);
        memmove(area + 9, area, n);
        unsigned forward = checksum(area, sizeof area);
        memmove(area, area + 13, n);
        unsigned backward = checksum(area, sizeof area);
        memset(area + 2, 0x1A5, n);
        unsigned filled = checksum(area, sizeof area);
        memcpy(other, area, n);
        int equal = memcmp(other, area, n);
        if (n) {
            other[n / 2] = 0x80;
            area[n / 2] = 0x7F;
        }
        int greater = sign(memcmp(other, area, n));
        int less = sign(memcmp(area, other, n));
        printf("%zu: %u %u %u %u %d %d %d\n", n, copied, forward, backward, filled, equal, greater, less);
    }

    fill_pattern(area, sizeof area, 3);
    memcpy(other, area, 24);
    memset(other + 24, 0, 40);
    memmove(other + 1, other, 12);
    printf("constant: %u %d\n", checksum(other, 64), sign(memcmp(other, area, 16)));

    unsigned char *result = memset(area, 'x', 5);
    printf("returned: %d %d\n", result == area, (unsigned char *)memcpy(other, area, 5) == other);
    copy_routine(other, "pointer", 8);
    printf("through a pointer: %s\n", (char *)other);

    struct big a = make_big(3), b;
    copy_big(&b, &a);
    global_big = b;
    struct big zero = {{0}};
    printf("big: %ld %ld %c%c%c %ld %d\n", b.values[99], global_big.values[50], b.tail[0], b.tail[1], b.tail[2], zero.values[77],
           memcmp(&a, &b, sizeof a) == 0);

    volatile struct big shared;
    shared = a;
    struct big back = shared;
    printf("volatile: %ld %c\n", back.values[42], back.tail[2]);

    a = a;
    assign_through(&a, &a);
    printf("onto itself: %ld %c %ld\n", a.values[99], a.tail[2], sum_big(a));

    union wide u, v;
    for (int i = 0; i < 90; i++)
        u.words[i] = i * 11;
    v = u;
    printf("union: %ld %u\n", v.words[89], checksum(v.bytes, sizeof v.bytes));

    struct big part = {{1, 2, 3}, "x"};
    printf("partial: %ld %ld %ld %d %d\n", part.values[0], part.values[2], part.values[50], part.tail[0], part.tail[1]);

    fill_pattern(area, sizeof area, 4);
    fill_pattern(other, sizeof other, 5);
    unsigned char *to = other, *from = area;
    size_t count = 10;
    memcpy(to++, from++, count--);
    unsigned char *moved = memmove(to, to + 1, (int)7);
    printf("once: %d %d %zu %d %u\n", (int)(to - other), (int)(from - area), count, moved == to, checksum(other, 20));
    char fill_char = 'z';
    signed char minus_one = -1;
    memset(area, fill_char, (short)4);
    memset(area + 4, minus_one, (long long)3);
    memset(area + 7, -2, 2);
    printf("converted: %d %d %d %d\n", area[0], area[4], area[6], area[8]);

    struct units64 w64, c64;
    struct units65 w65, c65;
    struct bytes65 t65, d65;
    for (int i = 0; i < 64; i++)
        w64.words[i] = 1000 + i;
    for (int i = 0; i < 65; i++) {
        w65.words[i] = 2000 + i;
        t65.text[i] = (char)('A' + i % 26);
    }
    c64 = w64;
    c65 = w65;
    d65 = t65;
    printf("limit: %ld %ld %ld %c%c\n", c64.words[63], c65.words[0], c65.words[64], d65.text[0], d65.text[64]);

    __builtin_memcpy(other, area, 9);
    __builtin_memset(other + 9, 'q', 3);
    __builtin_memmove(other + 1, other, 4);
    printf("builtins: %u %d %d\n", checksum(other, 12), sign(__builtin_memcmp(other, area, 9)), __builtin_memcmp(other + 9, "qqq", 3));
    return 0;
}
