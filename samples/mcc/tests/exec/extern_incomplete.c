#include <stdio.h>

/* Objects declared with an incomplete type (C11 6.2.5p22, 6.7p7: only a
 * definition needs a complete one), used before the definitions below
 * complete them. */
static int early(void)
{
    /* Before any file-scope declaration of `later`. */
    extern int later[];
    return later[2];
}

extern int table[];
static int *const third = &table[2];
/* Tentative definitions: one a later declaration sizes, one the end of the
 * translation unit gives one element (C11 6.9.2p2). */
int counts[];
int lone[];
extern const char message[];
struct point;
extern struct point origin;
/* Through typedefs: the second declaration sizes the first. */
typedef int unsized_t[];
typedef int three_t[3];
unsized_t typed;
three_t typed;
/* A string sizes an array whose type is a typedef of unknown size. */
typedef char text_t[];
static text_t greeting = "hello";

static int sum(int count)
{
    int total = 0;
    for (int i = 0; i < count; i++)
        total += table[i];
    return total;
}

static int *second(void)
{
    return &table[1];
}

static int last(void)
{
    extern int table[];
    return table[3];
}

static const char *text(void)
{
    return message;
}

static struct point *where(void)
{
    return &origin;
}

/* A block-scope array without linkage is its own object, whatever the
 * file-scope one of its name: two elements, not the four of `table`. */
static int shadow(void)
{
    int table[] = {40, 41};
    return table[1] + (int)sizeof table;
}

int table[] = {3, 5, 7, 11};
int later[3] = {4, 8, 15};
int counts[3];
const char message[] = "complete";
struct point {
    int x, y;
};
struct point origin = {2, 9};

int main(void)
{
    printf("%d %d %d %zu\n", sum(4), *second(), last(), sizeof table / sizeof table[0]);
    printf("%s %zu\n", text(), sizeof message);
    printf("%d %d\n", where()->x, where()->y);
    printf("%d %d %zu\n", early(), *third, sizeof later);
    counts[2] = 42;
    lone[0] = 7;
    printf("%d %d %d %zu\n", counts[0], counts[2], lone[0], sizeof counts);
    typed[2] = 5;
    printf("%d %zu\n", typed[2], sizeof typed);
    text_t local = "abc";
    printf("%s %zu %s %zu\n", greeting, sizeof greeting, local, sizeof local);
    printf("%d\n", shadow());
    return 0;
}
