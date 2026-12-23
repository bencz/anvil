#include <stdio.h>

/* Vector loops whose index is exact under its bound: signed and unsigned
 * indices over offset starts and every length to 37 (the vector loop, its
 * copies' offsets and the scalar remainder), the vector loop counting to
 * zero with streams starting at the arrays themselves, and a partition
 * whose two inner scans are widened while their narrow counters go on into
 * the outer loop (the scans' ends compared narrow there). */
enum { N = 300 };

static int src[N], dst[N];
static unsigned usrc[N], udst[N];

static void shift(int *out, const int *in, int start, int n)
{
    for (int i = start; i < n; i++)
        out[i] = in[i] + 3;
}

static void ushift(unsigned *out, const unsigned *in, unsigned start, unsigned n)
{
    for (unsigned i = start; i < n; i++)
        out[i] = in[i] + 7u;
}

static int partition(int *a, int lo, int hi)
{
    int pivot = a[(lo + hi) / 2];
    int i = lo - 1, j = hi + 1;
    for (;;) {
        do
            i++;
        while (a[i] < pivot);
        do
            j--;
        while (a[j] > pivot);
        if (i >= j)
            return j;
        int t = a[i];
        a[i] = a[j];
        a[j] = t;
    }
}

static void sort(int *a, int lo, int hi)
{
    while (lo < hi) {
        int p = partition(a, lo, hi);
        if (p - lo < hi - p) {
            sort(a, lo, p);
            lo = p + 1;
        } else {
            sort(a, p + 1, hi);
            hi = p;
        }
    }
}

int main(void)
{
    for (int i = 0; i < N; i++) {
        src[i] = (int)((i * 2654435761u) >> 18) - 9000;
        usrc[i] = i * 40503u + 4294967000u;
    }
    unsigned long long check = 0;
    static const int starts[] = {0, 1, 5, 37, 250};
    for (size_t s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
        for (int len = 0; len <= 37 && starts[s] + len <= N; len++) {
            int start = starts[s];
            for (int k = 0; k < N; k++) {
                dst[k] = -1;
                udst[k] = 1u;
            }
            shift(dst, src, start, start + len);
            ushift(udst, usrc, (unsigned)start, (unsigned)(start + len));
            for (int k = 0; k < N; k++)
                check = check * 31u + (unsigned)dst[k] + udst[k];
        }
    }
    printf("index check %llu\n", check);

    static int keys[N];
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < N; i++)
            keys[i] = (int)((i * (2654435761u + 40503u * (unsigned)round)) >> 20) - 2000;
        sort(keys, 0, N - 1);
        int ordered = 1;
        unsigned long long total = 0;
        for (int i = 0; i < N; i++) {
            ordered &= i == 0 || keys[i - 1] <= keys[i];
            total = total * 7u + (unsigned)keys[i];
        }
        printf("sort %d ordered %d total %llu\n", round, ordered, total);
    }
    return 0;
}
