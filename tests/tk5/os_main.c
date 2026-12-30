/* A C program compiled by MCC alone (--target=s370-mvs), linked with
 * PDPCLIB: PDPCLIB's start-up calls MAIN, MAIN calls the library (qsort
 * calls back into MAIN's module) and returns 0, or the number of the first
 * check that fails, as the step's condition code.  It prints nothing: MCC
 * writes its strings in ASCII, PDPCLIB reads EBCDIC.
 *   mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o os_main.s tests/tk5/os_main.c
 *   run_tk5.py --tk5 DIR run --expect-rc 0 os_main.s */

#include <stddef.h>

void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
void *malloc(size_t size);
void free(void *block);
void *memcpy(void *to, const void *from, size_t size);
size_t strlen(const char *text);
int abs(int value);
long labs(long value);

static int ascending(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return x < y ? -1 : x > y;
}

struct record { int key; double weight; char tag[6]; };

static struct record heaviest(const struct record *records, int count)
{
    struct record best = records[0];
    for (int i = 1; i < count; i++)
        if (records[i].weight > best.weight)
            best = records[i];
    return best;
}

static long long factorial(int n)
{
    return n <= 1 ? 1 : n * factorial(n - 1);
}

static int sum(int count, ...);

int main(void)
{
    int values[] = {42, -7, 19, 0, 88, 3, -21, 55};
    int count = (int)(sizeof(values) / sizeof(values[0]));
    qsort(values, (size_t)count, sizeof(values[0]), ascending);
    for (int i = 1; i < count; i++)
        if (values[i - 1] > values[i])
            return 1;
    int *copy = malloc(sizeof(values));
    if (!copy)
        return 2;
    memcpy(copy, values, sizeof(values));
    int total = 0;
    for (int i = 0; i < count; i++)
        total += abs(copy[i]);
    free(copy);
    if (total != 235)
        return 3;
    if (strlen("seven..") != 7 || labs(-123456L) != 123456L)
        return 4;
    struct record records[] = {{1, 2.5, "one"}, {2, 7.25, "two"}, {3, 4.0, "three"}};
    struct record best = heaviest(records, 3);
    if (best.key != 2 || best.weight != 7.25 || best.tag[1] != records[1].tag[1])
        return 5;
    if (factorial(15) != 1307674368000LL)
        return 6;
    if (sum(5, 1, 2, 3, 4, 5) != 15)
        return 7;
    return 0;
}

#include <stdarg.h>

static int sum(int count, ...)
{
    va_list ap;
    int total = 0;
    va_start(ap, count);
    for (int i = 0; i < count; i++)
        total += va_arg(ap, int);
    va_end(ap);
    return total;
}
