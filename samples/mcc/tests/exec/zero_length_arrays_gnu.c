/* GNU zero-length arrays: T[0] has a size (0), so it may be an element
 * (int a[3][0]) and a member anywhere in a record, unlike an array of
 * unknown size; a last member int t[0] reaches the storage after it. */
#include <stdio.h>

struct pair {
    int n;
    int empty[2][0];
    int after;
};

struct tail {
    int n;
    int t[0];
};

static int storage[4] = {3, 7, 8, 9};

int main(void)
{
    int a[3][0];
    int b = 5;
    struct pair pair = {1, {}, 2};
    struct tail *tail = (struct tail *)storage;
    printf("%d %d %d %d %d\n", (int)sizeof a, (int)sizeof a[1], (int)sizeof(struct pair), (int)sizeof(struct tail), b);
    printf("%d %d %d %d\n", pair.n, pair.after, tail->t[0], tail->t[2]);
    printf("%d\n", (int)((char *)&a[2] - (char *)&a[0]));
    return 0;
}
