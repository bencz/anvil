/* Subscripts whose index is itself a subscript close with "]]" and "]]]":
 * two or three bracket tokens, not an attribute's closer. */
#include <stdio.h>

static int table[8] = {10, 11, 12, 13, 14, 15, 16, 17};
static int grid[3][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {8, 9, 10, 11}};

static int pick(const unsigned char *s, const int *t)
{
    return t[s[0]] + t[s[1]];
}

#define AT(a, i) a[i]

int main(void)
{
    unsigned char s[3] = {2, 5, 1};
    int order[4] = {3, 0, 2, 1};
    int sum = pick(s, table);
    int deep = table[order[order[0]]];
    int cell = grid[s[2]][order[s[2]]];
    int macro = AT(table, AT(s, 1));
    int spaced = table[ s[0] ] + table[s[1] ];
    printf("%d %d %d %d %d\n", sum, deep, cell, macro, spaced);
    return 0;
}
