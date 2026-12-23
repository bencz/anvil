/* Runs tests/vector_call_codegen.c's f under qemu (built at -O0 with
 * -mcpu=power8): main puts a pattern in v20, which calls preserve, calls
 * f, and reads v20 back, so f must save and restore it; g, which f calls
 * with its vector in v20, writes v20 too (and, as clang compiles it,
 * restores it), and f's copy must come out right.  At -O0 clang keeps the
 * asm statements and the call in order, and v20 untouched between them;
 * nothing else ties them together. */
#include <stdio.h>
#include <string.h>

typedef int lanes_t __attribute__((vector_size(16)));

void f(lanes_t *p, lanes_t *q);

static int calls;

void g(void)
{
    calls++;
    __asm__ volatile("vspltisw 20, -1" ::: "v20");
}

int main(void)
{
    lanes_t in = {1, 2, 3, 4}, out = {0, 0, 0, 0}, kept;
    __asm__ volatile("vspltisw 20, 7" ::: "v20");
    f(&in, &out);
    __asm__ volatile("stxvd2x 52, 0, %0" : : "r"(&kept) : "memory");
    int ok = calls == 1 && memcmp(&in, &out, sizeof(in)) == 0;
    for (int lane = 0; lane < 4; lane++)
        ok &= kept[lane] == 7;
    printf("vector call: %s\n", ok ? "ok" : "FAILED");
    return !ok;
}
