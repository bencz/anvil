#include <stdio.h>

/* Hundreds of calls of small compares in one function, in straight code and
 * in loops: the optimizer inlines them while cleanup shrinks the caller
 * after each round, and still reaches a fixed point (the inliner spends a
 * growth budget per caller). */
static int c0(int x) { return x > 3; }
static int c1(int x) { return x > 10; }
static int c2(int x) { return x > 17; }
static int c3(int x) { return x > 24; }
static int c4(int x) { return x > 31; }
static int c5(int x) { return x > 38; }
static int c6(int x) { return x > 45; }
static int c7(int x) { return x > 52; }
static int c8(int x) { return x > 59; }
static int c9(int x) { return x > 66; }

#define CALLS(x) (c0(x) + c1(x) + c2(x) + c3(x) + c4(x) + c5(x) + c6(x) + c7(x) + c8(x) + c9(x))
#define GROUP(g) s += CALLS(a[(g) % 64] + (g));
#define GROUP5(g) GROUP(g) GROUP((g) + 1) GROUP((g) + 2) GROUP((g) + 3) GROUP((g) + 4)
#define LOOP(l) for (int i = 0; i < n; i++) s += CALLS(a[i] + (l));
#define LOOP5(l) LOOP(l) LOOP((l) + 1) LOOP((l) + 2) LOOP((l) + 3) LOOP((l) + 4)

static int straight(const int *a)
{
    int s = 0;
    GROUP5(0) GROUP5(5) GROUP5(10) GROUP5(15) GROUP5(20) GROUP5(25) GROUP5(30)
    return s;
}

static int loops(const int *a, int n)
{
    int s = 0;
    LOOP5(0) LOOP5(5) LOOP5(10) LOOP5(15) LOOP5(20) LOOP(25)
    return s;
}

int main(void)
{
    int a[64];
    for (int seed = 0; seed < 4; seed++) {
        for (int i = 0; i < 64; i++)
            a[i] = (i * 37 + seed * 11) % 101 - 20;
        printf("%d %d %d\n", straight(a), loops(a, 64), loops(a, seed * 5));
    }
    return 0;
}
