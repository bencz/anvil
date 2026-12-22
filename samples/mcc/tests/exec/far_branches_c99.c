/* Conditional branches over a loop body longer than the shortest
 * conditional branch reaches (32 KiB on ARM64 and PowerPC): a sign test, a
 * compare and a zero test leave the loop forward or skip ahead, the loop's
 * own test branches back over the whole body. */
#include <stdio.h>

static int g;
static volatile int source;

static void step(int a, int b, int c, int d, int e, int f, int h, int k)
{
    g = (g ^ a) + b - c + (d ^ e) + f - h + k;
}

#define STEP(k) step(i, k, k + 1, k + 2, k + 3, k + 4, k + 5, k + 6);
#define STEP8(k) STEP(k) STEP(k + 10) STEP(k + 20) STEP(k + 30) STEP(k + 40) STEP(k + 50) STEP(k + 60) STEP(k + 70)
#define STEP64(k) STEP8(k) STEP8(k + 80) STEP8(k + 160) STEP8(k + 240) STEP8(k + 320) STEP8(k + 400) STEP8(k + 480) STEP8(k + 560)

static void long_body(int n)
{
    for (int i = 0; i < n; i++) {
        int x = source;
        if (x < 0) {
            g = 1;
            break;
        }
        if (x == 7) {
            g = 3;
            break;
        }
        if (x == 0)
            g = 0 - g;
        STEP64(0) STEP64(640)
        STEP64(1280) STEP64(1920)
        STEP64(2560) STEP64(3200)
        STEP64(3840) STEP64(4480)
        STEP64(5120) STEP64(5760)
        STEP64(6400) STEP64(7040)
        STEP64(7680) STEP64(8320)
        STEP64(8960) STEP64(9600)
        STEP64(10240) STEP64(10880)
        STEP64(11520) STEP64(12160)
        STEP64(12800) STEP64(13440)
        STEP64(14080) STEP64(14720)
    }
}

int main(void)
{
    static const int inputs[] = {5, -1, 7, 0, 12};
    for (int k = 0; k < 5; k++) {
        source = inputs[k];
        g = 9;
        long_body(3);
        printf("%d: %d\n", inputs[k], g);
    }
    return 0;
}
