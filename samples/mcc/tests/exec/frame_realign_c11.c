/* Automatic objects aligned beyond what the callers keep at a call (C11
 * 6.7.5): the frame realigns, and what the function reaches through its
 * caller's frame stays in place: stack arguments, variadic arguments,
 * saved registers, floating-point values live across calls, variable
 * length arrays, recursion, a call made last and records aligned beyond
 * the stack passed and returned by value.  Each alignment is capped at the
 * most the target gives an automatic object (MCC predefines it). */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

#if defined(__MCC_MAX_STACK_ALIGNMENT__)
#define LIMIT __MCC_MAX_STACK_ALIGNMENT__
#else
#define LIMIT 4096
#endif
#define CAP(n) ((n) < LIMIT ? (n) : LIMIT)

static unsigned misaligned(const void *address, unsigned long align)
{
    return (unsigned)((uintptr_t)address & (align - 1));
}

struct wide {
    _Alignas(CAP(32)) int head;
    char tail[5];
};

static int touch(volatile char *bytes, int count)
{
    int sum = 0;
    for (int i = 0; i < count; i++) {
        bytes[i] = (char)(i * 3 + 1);
        sum += bytes[i];
    }
    return sum;
}

static long many(long a, long b, long c, long d, long e, long f, long g, long h, double x, double y)
{
    _Alignas(CAP(64)) char block[24];
    long sum = touch(block, 24);
    return sum + (long)misaligned(block, CAP(64)) + a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + (long)(x * 10.0) + (long)(y * 100.0);
}

static double kept(double scale, int rounds)
{
    _Alignas(CAP(32)) double table[4] = {1.5, 2.5, 3.5, 4.5};
    double total = 0.0, carried = scale * 0.5;
    for (int r = 0; r < rounds; r++) {
        total += table[r % 4] * carried + (double)touch((volatile char *)table + 32, 0);
        carried += 0.25;
    }
    return total + (double)misaligned(table, CAP(32));
}

static long variadic(int count, ...)
{
    _Alignas(CAP(128)) long saved[3] = {7, 8, 9};
    va_list args;
    va_start(args, count);
    long sum = 0;
    for (int i = 0; i < count; i++)
        sum += va_arg(args, long) * (i + 1);
    va_end(args);
    return sum + saved[0] + saved[1] + saved[2] + (long)misaligned(saved, CAP(128));
}

static unsigned varying(int n)
{
    unsigned bad = 0;
    _Alignas(16) char fixed[3] = {1, 2, 3};
    _Alignas(CAP(64)) char marks[2] = {4, 5};
    for (int round = 1; round <= n; round++) {
        _Alignas(CAP(32)) char vla[round * 5];
        struct wide records[round];
        vla[0] = (char)round;
        records[round - 1].head = round;
        bad += misaligned(vla, CAP(32)) + misaligned(records, CAP(32)) + misaligned(fixed, 16) + (unsigned)(vla[0] != round) + (unsigned)(records[round - 1].head != round);
        bad += (unsigned)touch(vla, round * 5) == 0;
    }
    return bad + fixed[2] + marks[1] + misaligned(marks, CAP(64));
}

static volatile int rounds = 6;

/* The realigned frame entered on one path only: a frame whose prologue
 * may move past the early return. */
static long early(int k)
{
    if (k < 0)
        return -1;
    _Alignas(CAP(64)) volatile char box[3] = {(char)k, 2, 3};
    return touch(box, 3) + (long)misaligned((const void *)box, CAP(64));
}

/* Values live across the call, in the registers the callee saves. */
static long across(int n)
{
    long a = n * 3L, b = n * 5L, c = n * 7L, d = n * 11L;
    unsigned bad = varying(n);
    return a + 2 * b + 3 * c + 4 * d + (long)bad;
}

static unsigned depth(int level)
{
    struct wide local = {level, "abcd"};
    if (level == 0)
        return misaligned(&local, CAP(32));
    return misaligned(&local, CAP(32)) + depth(level - 1) + (unsigned)(local.head != level) + (unsigned)(local.tail[3] != 'd');
}

static long last(long a, long b, long c, long d, long e, long f, long g)
{
    return a - b + c - d + e - f + g;
}

static long ends_in_call(long a, long b, long c, long d, long e, long f, long g)
{
    _Alignas(CAP(64)) volatile char mark[2] = {1, 2};
    long adjust = mark[0] + mark[1] + (long)misaligned((const void *)mark, CAP(64));
    return last(a + adjust, b, c, d, e, f, g);
}

struct quad {
    _Alignas(16) int head;
    char tail[5];
};

static struct quad by_value(struct quad q, int k, struct quad r)
{
    _Alignas(CAP(32)) char mark[2] = {(char)k, 1};
    /* The parameters' own addresses are left out: GCC's m68k reads them
     * where the caller's words left them. */
    q.head += k + r.head + mark[0] + (int)misaligned(mark, CAP(32));
    q.tail[0] = r.tail[1];
    return q;
}

static unsigned page(void)
{
    _Alignas(CAP(4096)) char big[16];
    big[0] = 9;
    return misaligned(big, CAP(4096)) + (unsigned)big[0];
}

int main(void)
{
    printf("%ld\n", many(1, 2, 3, 4, 5, 6, 7, 8, 0.5, 0.25));
    printf("%.3f\n", kept(3.0, 9));
    printf("%ld\n", variadic(5, 10L, 20L, 30L, 40L, 50L));
    printf("%u\n", varying(6));
    printf("%ld\n", across(rounds));
    printf("%ld %ld\n", early(rounds), early(-rounds));
    printf("%u\n", depth(5));
    printf("%ld\n", ends_in_call(1, 2, 3, 4, 5, 6, 7));
    printf("%u\n", page());
    struct quad q = {3, "abcd"}, r = {5, "wxyz"};
    struct quad back = by_value(q, 4, r);
    printf("%d %c %c %u\n", back.head, back.tail[0], back.tail[3], misaligned(&back, 16));
    return 0;
}
