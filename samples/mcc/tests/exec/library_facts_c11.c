#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What MCC tells ANVIL about the program: read-only objects (const tables,
 * block-scope static consts, string literals behind static pointers), the
 * effects of standard library routines (a reading routine does not end the
 * life of a value loaded before it; a store between two calls still does),
 * and calls that never return (their path is laid out cold). */

struct tally {
    int hits;
    int weight;
};

static const char *const names[] = {"alpha", "beta", "gamma", "beta", "delta", "beta"};
static const char *greeting = "hello, world";

/* A const view of a struct or enum type does not make its other objects
 * read-only. */
struct point {
    int x;
    int y;
};

enum mode { MODE_A, MODE_B };

static struct point origin = {1, 2};
static enum mode current = MODE_A;
static const enum mode fixed_mode = MODE_B;

static int point_sum(const struct point *p)
{
    return p->x + p->y;
}

static int bump(void)
{
    static struct point moved = {3, 4};
    moved.x += 10;
    return point_sum(&moved);
}

static int digit_value(int c)
{
    static const signed char values[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    return values[c & 15];
}

static int count_matches(struct tally *t, const char *const *words, int n, const char *key)
{
    int total = 0;
    for (int i = 0; i < n; i++) {
        if (strcmp(words[i], key) == 0) {
            t->hits++;
            total += t->weight;
        }
        total += t->weight + (int)strlen(words[i]);
    }
    return total;
}

static int rewritten_between_calls(char *buffer, int rounds)
{
    int sum = 0;
    for (int i = 0; i < rounds; i++) {
        size_t before = strlen(buffer);
        buffer[i % 8] = (char)('a' + i % 26);
        buffer[8 + i % 4] = i % 3 ? 'x' : '\0';
        sum += (int)(strlen(buffer) * 3 + before);
        sum += strchr(buffer, 'x') ? 1 : 0;
        sum += memcmp(buffer, "aaaa", 4) < 0 ? 5 : 7;
    }
    return sum;
}

static long classify(const char *text)
{
    long score = 0;
    for (const char *p = text; *p; p++) {
        if (isdigit((unsigned char)*p))
            score += 10 + digit_value(*p);
        else if (isalpha((unsigned char)*p))
            score += toupper((unsigned char)*p);
        else if (isspace((unsigned char)*p))
            score -= 3;
    }
    return score;
}

static double rounding(int n)
{
    double total = 0.0;
    for (int i = -n; i <= n; i++) {
        double x = i * 0.37;
        total += floor(x) * 2.0 + ceil(x) + fabs(x) + trunc(x) + round(x);
        total += abs(i) + labs((long)i * 3);
        total += sqrt(fabs(x));
        (void)fmax(x, 1.0);
    }
    return total;
}

static void fail(const char *what, int code)
{
    printf("failure: %s\n", what);
    exit(code);
}

static _Noreturn void give_up(int code)
{
    printf("giving up with %d\n", code);
    exit(code);
}

static int checked_sum(const int *values, int n)
{
    int sum = 0;
    for (int i = 0; i < n; i++) {
        if (values[i] < 0)
            fail("negative value", 3);
        sum += values[i];
    }
    if (sum > 1000)
        abort();
    return sum;
}

int main(void)
{
    struct tally t = {0, 4};
    char buffer[16] = "zzzzzzzzzzzz";
    int values[10];
    for (int i = 0; i < 10; i++)
        values[i] = i * i;

    int matches = count_matches(&t, names, 6, "beta");
    printf("matches %d hits %d\n", matches, t.hits);
    printf("rewritten %d buffer %s\n", rewritten_between_calls(buffer, 40), buffer);
    printf("classify %ld %ld\n", classify("Abc 123 x9 Z"), classify(greeting));
    printf("rounding %.6f\n", rounding(25));
    printf("digits %d %d %d\n", digit_value('7'), digit_value(5), digit_value(31));
    printf("greeting %s %c\n", greeting + 7, greeting[4]);
    origin.x = 7;
    current = MODE_B;
    int first_bump = bump();
    int second_bump = bump();
    printf("points %d %d %d %d\n", point_sum(&origin), first_bump, second_bump, (int)current + (int)fixed_mode);
    printf("checked %d\n", checked_sum(values, 10));
    if (t.hits != 3)
        give_up(5);
    values[4] = -1;
    checked_sum(values, 10);
    give_up(6);
}
