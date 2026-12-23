/* Addresses inside local objects passed on: a slot's address plus a
 * constant (array elements, struct members, an element before a pointer
 * into the array, offsets past 4 KB, 32 KB and 64 KB), each one
 * FRAME_ADDR with an addend in MachineIR. */
#include <stdio.h>
#include <string.h>

struct pair { int first; long long second; char tail[5]; };

static unsigned total;

static void fill_words(int *p, int n, int seed)
{
    for (int i = 0; i < n; i++)
        p[i] = seed + i;
}

static void note_bytes(const void *p, int bytes)
{
    const unsigned char *b = p;
    for (int i = 0; i < bytes; i++)
        total = total * 31 + b[i];
}

/* Called through pointers the compiler cannot see through: the addresses
 * stay addresses. */
static void (*volatile fill)(int *, int, int) = fill_words;
static void (*volatile note)(const void *, int) = note_bytes;

static int elements(int seed)
{
    int a[16];
    fill(a, 16, seed);
    fill(&a[7], 3, seed * 2);
    int *end = &a[15];
    fill(end - 9, 2, seed * 3);
    note(&a[1], 60);
    return a[6] + a[7] + a[9] + a[15];
}

static long long members(int seed)
{
    struct pair p[3];
    memset(p, 0, sizeof(p));
    fill(&p[1].first, 1, seed);
    note(&p[2].second, 8);
    p[2].second = seed * 1000LL;
    note(p[2].tail, 5);
    note(&p[0].tail[3], 2);
    return p[1].first + p[2].second;
}

/* Elements 4100, 32780 and 66000 bytes in. */
static long long far(int seed)
{
    static volatile int at = 16500;
    int big[17500];
    memset(big, seed, sizeof(big));
    fill(&big[1025], 2, seed);
    fill(&big[8195], 2, seed + 1);
    fill(&big[16500], 2, seed + 2);
    note(&big[17499], 4);
    return big[1025] + big[8195] + big[at];
}

int main(void)
{
    int a = elements(5);
    long long m = members(7);
    long long f = far(9);
    printf("%d %lld %lld %u\n", a, m, f, total);
    return 0;
}
