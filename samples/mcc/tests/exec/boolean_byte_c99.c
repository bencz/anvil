/* A comparison widened to a byte: zero-extended it is 0 or 1, and its
 * sign extension (a selection of -1 or 0) is 0 or all ones. */
#include <stdint.h>
#include <stdio.h>

uint8_t mask8(int a, int b) { return (uint8_t)((a != b) ? -1 : 0); }
int8_t signed_mask8(int a, int b) { return (int8_t)((a < b) ? -1 : 0); }
uint16_t mask16(int a, int b) { return (uint16_t)((a != b) ? -1 : 0); }
uint8_t flag8(int a, int b) { return (uint8_t)(a > b); }
uint64_t widened(int a, int b) { return (uint64_t)(uint8_t)((a != b) ? (int64_t)(int16_t)65535u : (int64_t)0); }

uint8_t (*volatile call_mask8)(int, int) = mask8;
int8_t (*volatile call_signed_mask8)(int, int) = signed_mask8;
uint16_t (*volatile call_mask16)(int, int) = mask16;
uint8_t (*volatile call_flag8)(int, int) = flag8;
uint64_t (*volatile call_widened)(int, int) = widened;

int main(void)
{
    static const int pairs[][2] = {{1, 2}, {2, 1}, {3, 3}, {-5, 4}};
    for (unsigned i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        int a = pairs[i][0], b = pairs[i][1];
        printf("%u %d %u %u %llu\n", call_mask8(a, b), call_signed_mask8(a, b), call_mask16(a, b), call_flag8(a, b),
               (unsigned long long)call_widened(a, b));
    }
    return 0;
}
