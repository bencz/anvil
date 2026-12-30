/* A C program compiled by MCC alone (--target=s370-mvs), linked with
 * PDPCLIB: PDPCLIB's start-up calls MAIN, MAIN calls the library (qsort
 * calls back into MAIN's module) and prints each check through PDPCLIB's
 * printf, which reads MCC's strings and character constants in EBCDIC
 * (IBM-1047, '\n' the NL character 0x15).  The step's condition code is
 * the number of failed checks.
 *   mcc --target=s370-mvs -std=c99 -O2 -I samples/mcc/includes -o os_main.s tests/tk5/os_main.c
 *   run_tk5.py --tk5 DIR run --expect tests/tk5/os_main.expected os_main.s */

#include <stddef.h>

int printf(const char *format, ...);
int sprintf(char *buffer, const char *format, ...);
int strcmp(const char *a, const char *b);
char *strchr(const char *text, int c);
int toupper(int c);
int isdigit(int c);
int isalpha(int c);
int atoi(const char *text);
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
void *malloc(size_t size);
void free(void *block);
void *memcpy(void *to, const void *from, size_t size);
size_t strlen(const char *text);
int abs(int value);
long labs(long value);

static int failures = 0;

static void check(const char *name, long got, long expected)
{
    printf("MCC %s %ld %s\n", name, got, got == expected ? "OK" : "FAIL");
    if (got != expected)
        failures++;
}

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

static int sorted_values(void)
{
    int values[] = {42, -7, 19, 0, 88, 3, -21, 55};
    int count = (int)(sizeof(values) / sizeof(values[0]));
    qsort(values, (size_t)count, sizeof(values[0]), ascending);
    for (int i = 1; i < count; i++)
        if (values[i - 1] > values[i])
            return 0;
    return values[0] * 100 + values[count - 1];
}

static int copied_total(void)
{
    static const int values[] = {42, -7, 19, 0, 88, 3, -21, 55};
    int *copy = malloc(sizeof(values));
    if (!copy)
        return -1;
    memcpy(copy, values, sizeof(values));
    int total = 0;
    for (int i = 0; i < 8; i++)
        total += abs(copy[i]);
    free(copy);
    return total;
}

static int letters(const char *text)
{
    int count = 0;
    for (; *text; text++)
        count += isalpha((unsigned char)*text) != 0;
    return count;
}

int main(void)
{
    char buffer[64];
    static const char equation[] = "x=[1]";
    check("qsort", sorted_values(), -21 * 100 + 88);
    check("malloc", copied_total(), 235);
    check("strlen", (long)strlen("seven.."), 7);
    check("labs", labs(-123456L), 123456L);
    struct record records[] = {{1, 2.5, "one"}, {2, 7.25, "two"}, {3, 4.0, "three"}};
    struct record best = heaviest(records, 3);
    check("record", best.key * 100 + (long)(best.weight * 4) + (best.tag[1] == 'w'), 230);
    check("factorial", factorial(15) == 1307674368000LL && factorial(20) > factorial(19), 1);
    check("varargs", sum(5, 1, 2, 3, 4, 5), 15);
    sprintf(buffer, "%d-%s-%c", 42, "ab", 'Z');
    check("sprintf", strcmp(buffer, "42-ab-Z") == 0, 1);
    check("atoi", atoi("  -1234x"), -1234);
    check("toupper", toupper('q') == 'Q' && toupper('[') == '[', 1);
    check("isdigit", isdigit('7') != 0 && !isdigit('a'), 1);
    check("isalpha", letters("A[b]c{D}e~F|g!h"), 8);
    check("strchr", (long)(strchr(equation, ']') - equation), 4);
    check("newline", strchr("a\nb", '\n') != NULL && '\n' == 0x15, 1);
    check("hexescape", "\x41"[0] == 0x41 && "A"[0] == 0xC1, 1);
    check("utf8", u8"A"[0] == 0x41, 1);
    printf("MCC text %s %c%c\n", "Hello, MVS: [brackets] {braces} ~tilde ^caret #!", 'o', 'k');
    printf("MCC failures %d\n", failures);
    return failures;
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
