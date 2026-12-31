/* setjmp and longjmp in frames realigned for objects aligned beyond what
 * the callers keep (C11 6.7.5, 7.13): a local jmp_buf beside an aligned
 * object and a variable length array, a longjmp from a nested call whose
 * own realigned frame holds a jmp_buf of its own and longjmps to it first,
 * and the volatile objects of each frame kept across the jumps.  Each
 * alignment is capped at the most the target gives an automatic object
 * (MCC predefines it). */
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>

#if defined(__MCC_MAX_STACK_ALIGNMENT__)
#define LIMIT __MCC_MAX_STACK_ALIGNMENT__
#else
#define LIMIT 4096
#endif
#define CAP(n) ((n) < LIMIT ? (n) : LIMIT)

static unsigned misaligned(const volatile void *address, unsigned long align)
{
    return (unsigned)((uintptr_t)address & (align - 1));
}

static jmp_buf *outer_env;
static volatile int jumped;

static int fill(volatile char *bytes, int count, int seed)
{
    int sum = 0;
    for (int i = 0; i < count; i++) {
        bytes[i] = (char)(seed + i);
        sum += bytes[i];
    }
    return sum;
}

/* Jumps to its own buffer once, then to the caller's with `value`. */
static void inner(int value, int count)
{
    jmp_buf own;
    _Alignas(CAP(128)) volatile char block[40];
    volatile char vla[count];
    volatile int stage = 0;
    int sum = fill(block, 40, value) + fill(vla, count, value * 2);
    if (setjmp(own) == 0) {
        stage = 1;
        longjmp(own, 7);
    }
    printf("inner: stage %d sum %d misaligned %u %u\n", stage, sum, misaligned(block, CAP(128)), misaligned(&own, _Alignof(jmp_buf)));
    jumped = value;
    longjmp(*outer_env, value);
}

static int outer(int rounds, int count)
{
    jmp_buf env;
    _Alignas(CAP(64)) volatile long words[6];
    volatile double vla[count];
    volatile int round = 0;
    volatile long total = 0;
    for (int i = 0; i < 6; i++)
        words[i] = i * 11;
    for (int i = 0; i < count; i++)
        vla[i] = i * 0.5;
    outer_env = &env;
    if (setjmp(env) != 0) {
        int value = jumped;
        total += value + words[value % 6] + (long)(vla[value % count] * 4.0);
        round++;
    }
    if (round < rounds)
        inner(round + 1, count + round);
    printf("outer: rounds %d total %ld misaligned %u %u\n", round, total, misaligned(words, CAP(64)), misaligned(&env, _Alignof(jmp_buf)));
    return (int)total;
}

int main(void)
{
    int first = outer(3, 5);
    int second = outer(1, 9);
    printf("results %d %d\n", first, second);
    return first + second == 98 ? 0 : 1;
}
