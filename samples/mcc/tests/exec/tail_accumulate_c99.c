/* Recursive returns of x op f(args), op a multiply, and, or or xor, as
 * loops through an accumulator from op's identity: fact (wrapping past
 * 2^64), a 32-bit product, masks folded by and and or, a xor checksum
 * over an array, and a function whose multiplying return loops while its
 * adding one keeps the call; a product whose join also counts the levels
 * keeps its calls (a loop would count one).  Every result must match.  Without the
 * loops (-O0, -O1) every call keeps its frame: the depths fit a PowerPC64
 * ELFv1 stack of 8 MiB at 112 bytes or more per frame. */
#include <stdio.h>

static unsigned long long fact(unsigned long long n) { return n <= 1 ? 1 : n * fact(n - 1); }

static unsigned product(unsigned n)
{
    if (n == 0)
        return 3;
    return (2 * n + 1) * product(n - 1);
}

static unsigned long long all_of(unsigned long long n) { return n == 0 ? ~0ull : (~(1ull << (n % 61)) | (n & 1)) & all_of(n - 1); }

static unsigned short any_of(unsigned short n) { return n == 0 ? 0 : (unsigned short)((1u << (n % 13)) | any_of((unsigned short)(n - 1))); }

static int checksum(const int *data, int count)
{
    if (count == 0)
        return 0x5a5a;
    return (data[count - 1] * 31) ^ checksum(data, count - 1);
}

static unsigned mixed(unsigned n)
{
    if (n == 0)
        return 1;
    if (n & 1)
        return n * mixed(n - 1);
    return n + mixed(n - 1);
}

static unsigned levels;

static unsigned counted(unsigned n)
{
    unsigned result;
    if (n == 0)
        result = 1;
    else
        result = n * counted(n - 1);
    levels++;
    return result;
}

static signed char narrow(signed char n) { return n == 0 ? 1 : (signed char)(n * narrow((signed char)(n - 1))); }

int main(void)
{
    int data[4096];
    for (int i = 0; i < 4096; i++)
        data[i] = i * 7919 - 1000;
    printf("%llu %llu %u %u\n", fact(20), fact(30000), product(10), product(20000));
    printf("%llx %llx %x %x\n", all_of(40), all_of(20000), any_of(9), any_of(20000));
    printf("%x %u %u %d\n", checksum(data, 4096), mixed(15), mixed(1000), narrow(5));
    unsigned product_of_levels = counted(12);
    printf("%u %u\n", product_of_levels, levels);
    return 0;
}
