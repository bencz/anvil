#include "bench.h"

uint32_t kstates(const uint8_t *s, size_t n);

/* Words, numbers and separators: a state change every few bytes.  Each
 * change is a call in return position, so the buffer bounds the depth of
 * calls where they stay calls. */
static uint8_t text[1 << 14];

int main(void)
{
    static const char sample[] = "int x1 = (Alpha + beta_7) * 42; { y = z / 3; }\n\tif (k != 0) Run(q);\n";
    for (size_t i = 0; i < sizeof(text); i++)
        text[i] = (uint8_t)sample[(i * 7 + i / 13) % (sizeof(sample) - 1)];
    uint32_t h = 0;
    for (int rep = 0; rep < BENCH_PICK(4000, 4); rep++)
        h ^= kstates(text + (rep & 7), sizeof(text) - 8) + (uint32_t)rep;
    printf("states %u\n", h);
    return 0;
}
