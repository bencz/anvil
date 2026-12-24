/* Grouped declarators whose parentheses hold array or function derivations
 * (C11 6.7.6p6: the parentheses only group): objects, a parameter, a
 * function's return type, type names in sizeof, nested groups, and record
 * members, which take the same declarators (6.7.2.1p1). */
#include <stdio.h>
#include <stddef.h>

static int one(void)
{
    return 1;
}

static int two(void)
{
    return 2;
}

static int three(void)
{
    return 3;
}

static int add(int a, int b)
{
    return a + b;
}

typedef int pair[2];

int (a[2]) = {5, 6};
int ((b))[2][3] = {{1, 2, 3}, {4, 5, 6}};
int (*(fp[3]))(void) = {one, two, three};
int (*(*pfp)[3])(void) = &fp;
char (*(rows[2]))[4];

struct record {
    int (*p)[2];
    int (*(table[2]))(void);
    int (*op)(int, int);
    int *(*q)[3];
    char (name[4]);
    pair two;
    int matrix[2][3];
    struct record *next;
    int const *const cp;
    int tail[];
};

union view {
    int (*a)[4];
    char bytes[sizeof(int (*)[4])];
};

static int sum(int (c[3]))
{
    return c[0] + c[1] + c[2] + (int)(sizeof(c) == sizeof(int *));
}

static int (*pick(int i))[3]
{
    static int table[2][3] = {{7, 8, 9}, {10, 11, 12}};
    return &table[i];
}

int main(void)
{
    int (local[4]) = {1, 2, 3, 4};
    int ((grid)[2])[3] = {{1, 1, 1}, {2, 2, 2}};
    char text[2][4] = {"abc", "xyz"};
    rows[0] = &text[0];
    rows[1] = &text[1];
    int values[3] = {4, 5, 6};
    printf("%d %d %d %d\n", (int)sizeof(a), a[1], (int)sizeof(b), b[1][2]);
    printf("%d %d %d %d\n", fp[0](), fp[2](), (*pfp)[1](), (int)(sizeof(fp) / sizeof(fp[0])));
    printf("%d %d %d %d\n", sum(values), (*pick(1))[2], (int)sizeof(local), (int)sizeof(grid));
    printf("%c %c %d %d\n", (*rows[0])[1], (*rows[1])[2], (int)sizeof(int ([4])), (int)sizeof(char (([3]))[2]));
    printf("%d\n", (int)(sizeof(int (*[5])[2]) / sizeof(int (*)[2])));

    int row[2] = {3, 4};
    int x = 9;
    int *cells[3] = {&x, &x, &x};
    struct record v = {&row, {three, two}, add, &cells, "abc", {1, 2}, {{1, 2, 3}, {4, 5, 6}}, NULL, &x};
    union view w;
    w.a = NULL;
    printf("%d %d %d %d %c\n", (*v.p)[1], v.table[1](), v.op(2, 3), *(*v.q)[2], v.name[2]);
    printf("%d %d %d %d\n", v.two[1], v.matrix[1][2], *v.cp, w.a == NULL);
    printf("%d %d %d\n", (int)(sizeof(v.name) + sizeof(v.table) / sizeof(v.table[0])), (int)(sizeof(union view) == sizeof(int (*)[4])),
           (int)(sizeof(struct record) - offsetof(struct record, tail)));
    return 0;
}
